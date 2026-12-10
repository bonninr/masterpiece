#pragma once
// What memory the program may still take before the system refuses it or
// ends the program, read from the system each time it is asked.
#include <cstdint>
#include <string>

namespace mp {

// Bytes this process can still allocate before the system stops it: on iOS
// the figure the system itself kills by; on Android and Linux the memory the
// kernel reports available; on Windows the physical memory free and the
// commit still open, the smaller; on macOS the free and reclaimable pages.
// -1 when the system gives no figure.
int64_t availableMemoryBytes();

// The most this process may hold at all, where the system sets a ceiling of
// its own below the computer's memory (iOS); -1 elsewhere.
int64_t processMemoryCeilingBytes();

// What a load leaves free for everything else the program and the system
// need while it plays: a fixed amount, what the system needs to run whatever
// memory the computer has (#1628). Windows and macOS 1 GB, Linux and Android
// 512 MB (their free figure already counts the file cache they can drop); a
// tenth of the memory where that is less, 100 MB on a 1 GB tablet. Under a
// ceiling of the system's own, the larger of 256 MB and 1/20 of it.
#if defined(_WIN32) || defined(__APPLE__)
inline constexpr int64_t kSystemReserveBytes = int64_t{1024} * 1024 * 1024;
#else
inline constexpr int64_t kSystemReserveBytes = int64_t{512} * 1024 * 1024;
#endif
inline constexpr int64_t desktopReserveBytes(int64_t total) {
  return total / 10 < kSystemReserveBytes ? total / 10 : kSystemReserveBytes;
}
int64_t memoryReserveBytes();

// The system's own figures behind availableMemoryBytes(), for the log: on
// Windows the physical memory and the commit apart, since either can be the
// one that runs short (#1277).
std::string memoryFigures();

// Page faults this process has taken so far, soft and hard, for timing
// blocks: a late block with faults in it waited on memory. -1 when the system
// gives no count.
int64_t processPageFaults();

}  // namespace mp
