// SPDX-License-Identifier: GPL-3.0-only
#include "SystemStats.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#endif

namespace mp {

namespace {

#if defined(_WIN32)
// The per-processor times of NtQuerySystemInformation, class 8. Its kernel
// time includes the idle time.
struct ProcessorTimes {
  LARGE_INTEGER idle;
  LARGE_INTEGER kernel;
  LARGE_INTEGER user;
  LARGE_INTEGER dpc;
  LARGE_INTEGER interrupt;
  ULONG interruptCount;
};
using QueryFn = LONG(WINAPI*)(int, void*, ULONG, ULONG*);

void readCores(SystemStats& s) {
  static const QueryFn query = [] {
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll != nullptr ? reinterpret_cast<QueryFn>(GetProcAddress(ntdll, "NtQuerySystemInformation")) : nullptr;
  }();
  if (query == nullptr) return;
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  std::vector<ProcessorTimes> times(info.dwNumberOfProcessors);
  ULONG got = 0;
  if (query(8, times.data(), static_cast<ULONG>(times.size() * sizeof(ProcessorTimes)), &got) != 0) return;
  times.resize(got / sizeof(ProcessorTimes));
  for (const auto& t : times) {
    const auto total = static_cast<uint64_t>(t.kernel.QuadPart + t.user.QuadPart);
    const auto idle = static_cast<uint64_t>(t.idle.QuadPart);
    s.cores.push_back({total > idle ? total - idle : 0, total});
  }
}

void readMemory(SystemStats& s) {
  PROCESS_MEMORY_COUNTERS pmc{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) s.programBytes = pmc.WorkingSetSize;
  MEMORYSTATUSEX m{};
  m.dwLength = sizeof m;
  if (GlobalMemoryStatusEx(&m)) {
    s.totalBytes = m.ullTotalPhys;
    s.freeBytes = m.ullAvailPhys;
  }
}

#elif defined(__APPLE__)
void readCores(SystemStats& s) {
  natural_t count = 0;
  processor_info_array_t info = nullptr;
  mach_msg_type_number_t n = 0;
  if (host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &count, &info, &n) != KERN_SUCCESS) return;
  for (natural_t c = 0; c < count; ++c) {
    const auto* ticks = reinterpret_cast<const processor_cpu_load_info*>(info) + c;
    const uint64_t user = ticks->cpu_ticks[CPU_STATE_USER];
    const uint64_t system = ticks->cpu_ticks[CPU_STATE_SYSTEM];
    const uint64_t nice = ticks->cpu_ticks[CPU_STATE_NICE];
    const uint64_t idle = ticks->cpu_ticks[CPU_STATE_IDLE];
    s.cores.push_back({user + system + nice, user + system + nice + idle});
  }
  vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(info), n * sizeof(integer_t));
}

void readMemory(SystemStats& s) {
  mach_task_basic_info_data_t task{};
  mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
  if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&task), &n) == KERN_SUCCESS)
    s.programBytes = task.resident_size;
  uint64_t total = 0;
  size_t len = sizeof total;
  if (sysctlbyname("hw.memsize", &total, &len, nullptr, 0) == 0) s.totalBytes = total;
  vm_statistics64_data_t vm{};
  mach_msg_type_number_t vn = HOST_VM_INFO64_COUNT;
  vm_size_t page = 0;
  if (host_page_size(mach_host_self(), &page) == KERN_SUCCESS &&
      host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &vn) == KERN_SUCCESS)
    s.freeBytes = static_cast<uint64_t>(vm.free_count + vm.inactive_count) * page;
  if (s.freeBytes > s.totalBytes) s.freeBytes = s.totalBytes;
}

#elif defined(__linux__)
void readCores(SystemStats& s) {
  std::ifstream in("/proc/stat");
  std::string line;
  while (std::getline(in, line)) {
    // "cpuN user nice system idle iowait irq softirq steal ...": every
    // numbered processor; the first line, "cpu", is their sum.
    if (line.size() < 4 || line.compare(0, 3, "cpu") != 0 || line[3] < '0' || line[3] > '9') continue;
    std::istringstream fields(line.substr(line.find(' ')));
    uint64_t v[8] = {};
    for (auto& x : v) fields >> x;
    const uint64_t idle = v[3] + v[4];
    uint64_t total = 0;
    for (const auto x : v) total += x;
    s.cores.push_back({total > idle ? total - idle : 0, total});
  }
}

void readMemory(SystemStats& s) {
  const auto page = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
  if (std::FILE* f = std::fopen("/proc/self/statm", "r")) {
    unsigned long long size = 0, resident = 0;
    if (std::fscanf(f, "%llu %llu", &size, &resident) == 2) s.programBytes = resident * page;
    std::fclose(f);
  }
  std::ifstream in("/proc/meminfo");
  std::string key;
  uint64_t kb = 0;
  std::string unit;
  while (in >> key >> kb) {
    std::getline(in, unit);
    if (key == "MemTotal:") s.totalBytes = kb * 1024;
    if (key == "MemAvailable:") s.freeBytes = kb * 1024;
  }
}

#else
void readCores(SystemStats&) {}
void readMemory(SystemStats&) {}
#endif

}  // namespace

SystemStats readSystemStats() {
  SystemStats s;
  readCores(s);
  readMemory(s);
  return s;
}

std::vector<float> coreLoads(const SystemStats& before, const SystemStats& after) {
  std::vector<float> out;
  if (before.cores.size() != after.cores.size()) return out;
  out.reserve(after.cores.size());
  for (size_t c = 0; c < after.cores.size(); ++c) {
    const auto& a = before.cores[c];
    const auto& b = after.cores[c];
    const uint64_t total = b.total > a.total ? b.total - a.total : 0;
    const uint64_t busy = b.busy > a.busy ? b.busy - a.busy : 0;
    float load = total > 0 ? static_cast<float>(static_cast<double>(busy) / static_cast<double>(total)) : 0.0f;
    if (load < 0.0f) load = 0.0f;
    if (load > 1.0f) load = 1.0f;
    out.push_back(load);
  }
  return out;
}

}  // namespace mp
