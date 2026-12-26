#include "RealtimeThread.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// CPU sets, for binding render threads (Windows 10 and later).
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <avrt.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#include <string>
#include <mutex>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(__ANDROID__)
#include <atomic>
#include <cerrno>
#include <cstring>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#endif

namespace mp::realtime {

#if !defined(_WIN32)
bool keepFullSpeed() { return false; }
#endif

std::vector<int> bindingOrder(const std::vector<Processor>& processors) {
  // Each processor's place on its core: 0 for the first of the core, 1 for
  // its second thread.
  struct Ranked {
    Processor p;
    int place = 0;
  };
  std::vector<Ranked> ranked;
  ranked.reserve(processors.size());
  std::map<int, int> seen;
  for (const auto& p : processors) ranked.push_back({p, seen[p.core]++});
  std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
    if (a.place != b.place) return a.place < b.place;
    if (a.p.speed != b.p.speed) return a.p.speed > b.p.speed;
    return a.p.id < b.p.id;
  });
  std::vector<int> order;
  order.reserve(ranked.size());
  for (const auto& r : ranked) order.push_back(r.p.id);
  return order;
}

#if defined(_WIN32)

// The thread's MMCSS registration, kept to undo it.
static thread_local HANDLE mmcss = nullptr;

// Hybrid processors (Intel since the 12th generation) put a thread the
// system judges unimportant on the efficiency cores, at a lower clock.
// Asked for, never: a render thread that runs slow makes the block late.
bool keepFullSpeed() {
#ifdef THREAD_POWER_THROTTLING_CURRENT_VERSION
  THREAD_POWER_THROTTLING_STATE state{};
  state.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
  state.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
  state.StateMask = 0;
  return SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &state, sizeof(state)) != 0;
#else
  return false;
#endif
}

bool supported() { return true; }
const char* method() { return "MMCSS Pro Audio"; }
std::string refusal() { return {}; }

bool makeRealtime(double) {
  keepFullSpeed();
  if (mmcss == nullptr) {
    DWORD task = 0;
    mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  }
  return mmcss != nullptr;
}

void makeNormal() {
  if (mmcss != nullptr) AvRevertMmThreadCharacteristics(mmcss);
  mmcss = nullptr;
}

// JUCE puts its WASAPI thread in MMCSS itself. An ASIO driver runs a thread of
// its own, an ordinary one where the driver leaves it so: below the render
// threads it hands work to and waits for, and on a hybrid processor open to an
// efficiency core at a lower clock. A thread MMCSS has already stays as it is.
AudioThread setAudioThread(bool on, double blockSeconds) {
  const bool fast = keepFullSpeed();
  if (!on) {
    makeNormal();
    return fast ? AudioThread::FullSpeed : AudioThread::Ordinary;
  }
  SetLastError(ERROR_SUCCESS);
  if (makeRealtime(blockSeconds)) return AudioThread::Raised;
  return GetLastError() == ERROR_THREAD_ALREADY_IN_TASK ? AudioThread::Already : AudioThread::Refused;
}

#if defined(_WIN32_WINNT) && _WIN32_WINNT >= 0x0A00
// The system's CPU sets in binding order, read once. The efficiency class is
// higher on the performance cores of a hybrid processor.
static const std::vector<ULONG>& cpuSetOrder() {
  static const std::vector<ULONG> order = [] {
    std::vector<ULONG> ids;
    ULONG length = 0;
    GetSystemCpuSetInformation(nullptr, 0, &length, GetCurrentProcess(), 0);
    if (length == 0) return ids;
    std::vector<char> buffer(length);
    if (!GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buffer.data()), length,
                                    &length, GetCurrentProcess(), 0))
      return ids;
    std::vector<Processor> list;
    std::vector<ULONG> setIds;
    for (ULONG at = 0; at + sizeof(DWORD) * 2 <= length;) {
      const auto* info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + at);
      if (info->Size == 0) break;
      if (info->Type == CpuSetInformation) {
        Processor p;
        p.id = static_cast<int>(setIds.size());
        p.speed = info->CpuSet.EfficiencyClass;
        p.core = static_cast<int>(info->CpuSet.Group) * 256 + info->CpuSet.CoreIndex;
        list.push_back(p);
        setIds.push_back(info->CpuSet.Id);
      }
      at += info->Size;
    }
    for (const int i : bindingOrder(list)) ids.push_back(setIds[static_cast<size_t>(i)]);
    return ids;
  }();
  return order;
}

static thread_local bool bound = false;

bool bindingSupported() { return !cpuSetOrder().empty(); }

bool bindToSlot(int slot) {
  const auto& order = cpuSetOrder();
  if (order.empty() || slot < 0) return false;
  const ULONG id = order[static_cast<size_t>(slot) % order.size()];
  if (!SetThreadSelectedCpuSets(GetCurrentThread(), &id, 1)) return false;
  bound = true;
  return true;
}

void unbind() {
  if (!bound) return;
  SetThreadSelectedCpuSets(GetCurrentThread(), nullptr, 0);
  bound = false;
}
#else
bool bindingSupported() { return false; }
bool bindToSlot(int) { return false; }
void unbind() {}
#endif

#elif defined(__APPLE__)

static thread_local bool timeConstrained = false;

bool supported() { return true; }
const char* method() { return "Mach time constraint"; }
std::string refusal() { return {}; }

// A share may take up to a block, as JUCE asks of a thread made with the
// audio processing time. Only a thread like this can join the audio
// device's workgroup.
bool makeRealtime(double blockSeconds) {
  mach_timebase_info_data_t base{};
  mach_timebase_info(&base);
  const double seconds = std::clamp(blockSeconds, 0.0005, 0.05);
  const double ticks = seconds * 1e9 * static_cast<double>(base.denom) / static_cast<double>(base.numer);
  thread_time_constraint_policy_data_t policy;
  policy.period = 0;
  policy.computation = static_cast<uint32_t>(ticks);
  policy.constraint = policy.computation;
  policy.preemptible = true;
  timeConstrained = thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                                      reinterpret_cast<thread_policy_t>(&policy),
                                      THREAD_TIME_CONSTRAINT_POLICY_COUNT) == KERN_SUCCESS;
  return timeConstrained;
}

void makeNormal() {
  if (!timeConstrained) return;
  thread_standard_policy_data_t policy{};
  thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_STANDARD_POLICY,
                    reinterpret_cast<thread_policy_t>(&policy), THREAD_STANDARD_POLICY_COUNT);
  timeConstrained = false;
}

// Core Audio's own thread is real-time already.
AudioThread setAudioThread(bool, double) { return AudioThread::Already; }

// The system places every thread itself; a thread has no way to be bound.
bool bindingSupported() { return false; }
bool bindToSlot(int) { return false; }
void unbind() {}

#elif defined(__linux__) && !defined(__ANDROID__)

// What the thread had before, to give it back.
struct Saved {
  bool changed = false;
  int policy = SCHED_OTHER;
  sched_param param{};
};
static thread_local Saved saved;

// Above every ordinary thread and below the kernel's interrupt threads (50
// on a real-time kernel). A user may have less: the audio group's limit, or
// none at all, and then the system says no.
static int priority() {
  constexpr int kWanted = 40;
  if (geteuid() == 0) return kWanted;
  rlimit limit{};
  if (getrlimit(RLIMIT_RTPRIO, &limit) != 0) return 0;
  if (limit.rlim_cur == RLIM_INFINITY) return kWanted;
  return static_cast<int>(std::min<rlim_t>(limit.rlim_cur, kWanted));
}

// rtkit, the service desktops run to hand out real-time priority on request
// (PipeWire takes its own that way), for a user the limits give none; inside
// the Flatpak, the desktop portal in front of it. Reached over D-Bus with
// sd-bus, loaded when first needed, so the program does not depend on it and
// runs as before where it is missing.
struct BusError {
  const char* name = nullptr;
  const char* message = nullptr;
  int needFree = 0;
};
using BusOpen = int (*)(void**);
using BusCall = int (*)(void*, const char*, const char*, const char*, const char*, BusError*, void**,
                        const char*, ...);
using BusGet = int (*)(void*, const char*, const char*, const char*, const char*, BusError*, char, void*);
using BusUnref = void* (*)(void*);
using BusErrorFree = void (*)(BusError*);

struct Kit {
  bool tried = false;
  void* bus = nullptr;
  const char* destination = nullptr;
  const char* path = nullptr;
  const char* interface = nullptr;
  const char* name = nullptr;
  int maxPriority = 0;
  int64_t rttimeMax = 0; // microseconds
  BusCall call = nullptr;
  BusUnref unrefMessage = nullptr;
  BusErrorFree freeError = nullptr;
  // Threads it has made real-time, and its answer the first time it said no
  // (polkit gives rtkit only to the active desktop session: a program started
  // over SSH is refused).
  int granted = 0;
  std::string refusal;
};
// One bus connection for every thread, and sd-bus wants one caller at a time.
static std::mutex kitMutex;
static Kit kit;

// Found once; nullptr when there is none, or it gives nothing.
static Kit* findKit() {
  if (kit.tried) return kit.bus != nullptr ? &kit : nullptr;
  kit.tried = true;
  void* lib = dlopen("libsystemd.so.0", RTLD_NOW | RTLD_LOCAL);
  if (lib == nullptr) return nullptr;
  const auto openSystem = reinterpret_cast<BusOpen>(dlsym(lib, "sd_bus_open_system"));
  const auto openUser = reinterpret_cast<BusOpen>(dlsym(lib, "sd_bus_open_user"));
  const auto get = reinterpret_cast<BusGet>(dlsym(lib, "sd_bus_get_property_trivial"));
  const auto unrefBus = reinterpret_cast<BusUnref>(dlsym(lib, "sd_bus_unref"));
  kit.call = reinterpret_cast<BusCall>(dlsym(lib, "sd_bus_call_method"));
  kit.unrefMessage = reinterpret_cast<BusUnref>(dlsym(lib, "sd_bus_message_unref"));
  kit.freeError = reinterpret_cast<BusErrorFree>(dlsym(lib, "sd_bus_error_free"));
  if (openSystem == nullptr || openUser == nullptr || get == nullptr || unrefBus == nullptr ||
      kit.call == nullptr || kit.unrefMessage == nullptr || kit.freeError == nullptr)
    return nullptr;

  const bool sandboxed = access("/.flatpak-info", F_OK) == 0;
  if (sandboxed) {
    kit.destination = "org.freedesktop.portal.Desktop";
    kit.path = "/org/freedesktop/portal/desktop";
    kit.interface = "org.freedesktop.portal.Realtime";
    kit.name = "the realtime portal";
  } else {
    kit.destination = "org.freedesktop.RealtimeKit1";
    kit.path = "/org/freedesktop/RealtimeKit1";
    kit.interface = "org.freedesktop.RealtimeKit1";
    kit.name = "rtkit";
  }
  void* bus = nullptr;
  if ((sandboxed ? openUser : openSystem)(&bus) < 0 || bus == nullptr) return nullptr;
  int32_t maxPriority = 0;
  int64_t rttimeMax = 0;
  BusError e1, e2;
  const bool read = get(bus, kit.destination, kit.path, kit.interface, "MaxRealtimePriority", &e1, 'i',
                        &maxPriority) >= 0 &&
                    get(bus, kit.destination, kit.path, kit.interface, "RTTimeUSecMax", &e2, 'x',
                        &rttimeMax) >= 0;
  kit.freeError(&e1);
  kit.freeError(&e2);
  if (!read || maxPriority <= 0 || rttimeMax <= 0) {
    unrefBus(bus);
    return nullptr;
  }
  kit.bus = bus;
  kit.maxPriority = maxPriority;
  kit.rttimeMax = rttimeMax;
  return &kit;
}

// The calling thread, real-time through the kit. Its condition: a limit on
// the CPU time a real-time thread may take without sleeping, no more than it
// allows (200 ms by default; the kernel stops a program that passes it). A
// render thread sleeps between blocks, and the ALSA thread in its wait for the
// device, so neither comes near it.
static bool askKit(int wanted) {
  const std::lock_guard<std::mutex> lock(kitMutex);
  Kit* const k = findKit();
  if (k == nullptr) return false;
  rlimit rttime{};
  if (getrlimit(RLIMIT_RTTIME, &rttime) != 0) return false;
  const auto allowed = static_cast<rlim_t>(k->rttimeMax);
  if (rttime.rlim_max == RLIM_INFINITY || rttime.rlim_max > allowed) {
    const rlimit limit{allowed, allowed};
    if (setrlimit(RLIMIT_RTTIME, &limit) != 0) return false;
  }
  BusError error;
  void* reply = nullptr;
  const auto pid = static_cast<uint64_t>(getpid());
  const auto tid = static_cast<uint64_t>(syscall(SYS_gettid));
  const auto priority = static_cast<uint32_t>(std::min(wanted, k->maxPriority));
  const int r = k->call(k->bus, k->destination, k->path, k->interface, "MakeThreadRealtimeWithPID", &error,
                        &reply, "ttu", pid, tid, priority);
  if (reply != nullptr) k->unrefMessage(reply);
  if (r >= 0)
    ++k->granted;
  else if (k->refusal.empty())
    k->refusal = error.name != nullptr ? error.name : "refused";
  k->freeError(&error);
  return r >= 0;
}

bool supported() { return true; }

const char* method() {
  if (priority() > 0) return "SCHED_FIFO";
  const std::lock_guard<std::mutex> lock(kitMutex);
  const Kit* const k = findKit();
  return k != nullptr && (k->granted > 0 || k->refusal.empty()) ? k->name : "";
}

std::string refusal() {
  const std::lock_guard<std::mutex> lock(kitMutex);
  return kit.granted == 0 ? kit.refusal : std::string();
}

bool makeRealtime(double) {
  Saved before;
  if (!saved.changed && pthread_getschedparam(pthread_self(), &before.policy, &before.param) != 0)
    return false;
  const int p = priority();
  bool done = false;
  if (p > 0) {
    sched_param param{};
    param.sched_priority = p;
    done = pthread_setschedparam(pthread_self(), SCHED_FIFO, &param) == 0;
  } else {
    done = askKit(40);
  }
  if (!done) return false;
  if (!saved.changed) {
    saved = before;
    saved.changed = true;
  }
  return true;
}

void makeNormal() {
  if (!saved.changed) return;
  pthread_setschedparam(pthread_self(), saved.policy, &saved.param);
  saved.changed = false;
}

AudioThread setAudioThread(bool on, double blockSeconds) {
  if (!on) {
    makeNormal();
    return AudioThread::Ordinary;
  }
  int policy = SCHED_OTHER;
  sched_param param{};
  if (pthread_getschedparam(pthread_self(), &policy, &param) != 0) return AudioThread::Refused;
  // JACK's thread, real-time at the priority the server chose: left so.
  if (!saved.changed && (policy == SCHED_FIFO || policy == SCHED_RR)) return AudioThread::Already;
  return makeRealtime(blockSeconds) ? AudioThread::Raised : AudioThread::Refused;
}

// A number from a file under /sys, or -1.
static long sysNumber(const std::string& path) {
  std::FILE* f = std::fopen(path.c_str(), "r");
  if (f == nullptr) return -1;
  long v = -1;
  if (std::fscanf(f, "%ld", &v) != 1) v = -1;
  std::fclose(f);
  return v;
}

// The processors the program may use, as it started, and the order the
// workers take them in: read once, before any thread is bound.
struct Binding {
  cpu_set_t allowed{};
  bool known = false;
  std::vector<int> order;
};

static const Binding& binding() {
  static const Binding b = [] {
    Binding r;
    CPU_ZERO(&r.allowed);
    if (sched_getaffinity(0, sizeof(r.allowed), &r.allowed) != 0) return r;
    r.known = true;
    std::vector<Processor> list;
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
      if (!CPU_ISSET(cpu, &r.allowed)) continue;
      const std::string dir = "/sys/devices/system/cpu/cpu" + std::to_string(cpu);
      Processor p;
      p.id = cpu;
      // The highest clock in MHz: big and little cores differ in it.
      p.speed = static_cast<int>(std::max(0L, sysNumber(dir + "/cpufreq/cpuinfo_max_freq")) / 1000);
      const long package = std::max(0L, sysNumber(dir + "/topology/physical_package_id"));
      const long core = sysNumber(dir + "/topology/core_id");
      p.core = core < 0 ? cpu : static_cast<int>(package * 65536 + core);
      list.push_back(p);
    }
    r.order = bindingOrder(list);
    return r;
  }();
  return b;
}

static thread_local bool bound = false;

bool bindingSupported() { return binding().known && !binding().order.empty(); }

bool bindToSlot(int slot) {
  const Binding& b = binding();
  if (!b.known || b.order.empty() || slot < 0) return false;
  cpu_set_t one;
  CPU_ZERO(&one);
  CPU_SET(b.order[static_cast<size_t>(slot) % b.order.size()], &one);
  if (pthread_setaffinity_np(pthread_self(), sizeof(one), &one) != 0) return false;
  bound = true;
  return true;
}

void unbind() {
  if (!bound) return;
  const Binding& b = binding();
  pthread_setaffinity_np(pthread_self(), sizeof(b.allowed), &b.allowed);
  bound = false;
}

#elif defined(__ANDROID__)

// Android keeps real-time scheduling for its own audio callback. The threads
// an app starts are ordinary ones, and drawing the screen comes before them
// while the callback waits for their share of the block. An app may give them
// the priority of urgent audio work: THREAD_PRIORITY_URGENT_AUDIO.
static constexpr int kUrgentAudio = -19;
static thread_local bool raised = false;
static thread_local int before = 0;
static std::atomic<int> refusedWith{0};

bool supported() { return true; }
const char* method() { return refusedWith.load() == 0 ? "URGENT_AUDIO" : ""; }

std::string refusal() {
  const int e = refusedWith.load();
  return e == 0 ? std::string() : std::string(std::strerror(e));
}

bool makeRealtime(double) {
  if (raised) return true;
  // The process number 0 is the calling thread alone. Its priority may be -1,
  // which is also the answer of a call that failed.
  errno = 0;
  const int was = getpriority(PRIO_PROCESS, 0);
  if (errno != 0 || setpriority(PRIO_PROCESS, 0, kUrgentAudio) != 0) {
    refusedWith.store(errno);
    return false;
  }
  before = was;
  raised = true;
  return true;
}

void makeNormal() {
  if (!raised) return;
  setpriority(PRIO_PROCESS, 0, before);
  raised = false;
}

AudioThread setAudioThread(bool on, double blockSeconds) {
  int policy = SCHED_OTHER;
  sched_param param{};
  if (pthread_getschedparam(pthread_self(), &policy, &param) != 0) return AudioThread::Refused;
  policy &= ~SCHED_RESET_ON_FORK;
  if (policy == SCHED_FIFO || policy == SCHED_RR) return AudioThread::Already;
  if (!on) {
    makeNormal();
    return AudioThread::Ordinary;
  }
  return makeRealtime(blockSeconds) ? AudioThread::Raised : AudioThread::Refused;
}

// The system places the threads by the performance hints (BlockHints.h).
bool bindingSupported() { return false; }
bool bindToSlot(int) { return false; }
void unbind() {}

#else

bool supported() { return false; }
const char* method() { return ""; }
std::string refusal() { return {}; }
bool makeRealtime(double) { return false; }
void makeNormal() {}
AudioThread setAudioThread(bool, double) { return AudioThread::Ordinary; }
bool bindingSupported() { return false; }
bool bindToSlot(int) { return false; }
void unbind() {}

#endif

} // namespace mp::realtime
