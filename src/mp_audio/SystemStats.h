// SPDX-License-Identifier: GPL-3.0-only
// The computer as the live statistics show it (#1421): the time each logical
// processor has been busy so far, and the memory of the program and of the
// computer. Read only while the statistics window is open.
#pragma once

#include <cstdint>
#include <vector>

namespace mp {

struct CoreTimes {
  uint64_t busy = 0;   // ticks not idle
  uint64_t total = 0;  // every tick
};

struct SystemStats {
  std::vector<CoreTimes> cores;  // empty where the system does not tell
  uint64_t programBytes = 0;     // the program's resident memory
  uint64_t totalBytes = 0;       // the computer's memory
  uint64_t freeBytes = 0;        // what the computer still has available
};

SystemStats readSystemStats();

// Each core's load between two readings, 0 to 1; empty when the two do not
// have the same cores.
std::vector<float> coreLoads(const SystemStats& before, const SystemStats& after);

}  // namespace mp
