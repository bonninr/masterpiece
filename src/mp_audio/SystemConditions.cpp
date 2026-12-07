#include "SystemConditions.h"
#include <system_error>
#include <string>
#include <filesystem>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <pdh.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_host.h>
#else
#include <dirent.h>
#endif

namespace mp {

namespace {

// Busy and total processor time so far, in the system's own units.
bool readTimes(uint64_t& busy, uint64_t& total) {
#if defined(_WIN32)
  FILETIME idle, kernel, user;
  if (!GetSystemTimes(&idle, &kernel, &user)) return false;
  const auto v = [](const FILETIME& f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
  total = v(kernel) + v(user);  // kernel time includes idle time
  busy = total - v(idle);
  return true;
#elif defined(__APPLE__)
  host_cpu_load_info_data_t info;
  mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
  if (host_statistics(mach_host_self(), HOST_CPU_LOAD_INFO, reinterpret_cast<host_info_t>(&info), &count) !=
      KERN_SUCCESS)
    return false;
  const uint64_t u = info.cpu_ticks[CPU_STATE_USER], s = info.cpu_ticks[CPU_STATE_SYSTEM],
                 n = info.cpu_ticks[CPU_STATE_NICE], i = info.cpu_ticks[CPU_STATE_IDLE];
  busy = u + s + n;
  total = busy + i;
  return true;
#else
  std::ifstream f("/proc/stat");
  std::string cpu;
  uint64_t user = 0, nice = 0, sys = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
  if (!(f >> cpu >> user >> nice >> sys >> idle >> iowait >> irq >> softirq >> steal) || cpu != "cpu") return false;
  busy = user + nice + sys + irq + softirq + steal;
  total = busy + idle + iowait;
  return true;
#endif
}

#if !defined(_WIN32) && !defined(__APPLE__)
// Linux: thermal zones and hwmon sensors, in millidegrees.
double readMilli(const std::string& path) {
  std::ifstream f(path);
  long v = 0;
  return (f >> v) ? v / 1000.0 : -1.0;
}
std::string readLine(const std::string& path) {
  std::ifstream f(path);
  std::string s;
  std::getline(f, s);
  return s;
}
bool namesProcessor(const std::string& t) {
  for (const char* k : {"x86_pkg", "cpu", "coretemp", "k10temp", "zenpower", "soc", "pkg"})
    if (t.find(k) != std::string::npos) return true;
  return false;
}
std::vector<std::string> entries(const std::string& dir, const std::string& prefix) {
  std::vector<std::string> out;
  if (DIR* d = opendir(dir.c_str())) {
    while (dirent* e = readdir(d)) {
      const std::string n = e->d_name;
      if (n.rfind(prefix, 0) == 0) out.push_back(dir + "/" + n);
    }
    closedir(d);
  }
  return out;
}
#endif

}  // namespace

void ProcessorBusy::begin() { ok_ = readTimes(busy_, total_); }

int ProcessorBusy::percent() const {
  uint64_t busy = 0, total = 0;
  if (!ok_ || !readTimes(busy, total) || total <= total_) return -1;
  const double p = 100.0 * double(busy - busy_) / double(total - total_);
  return static_cast<int>(std::lround(std::max(0.0, std::min(100.0, p))));
}

double processorTemperatureC() {
#if defined(_WIN32)
  // The thermal zone counter needs no administrator rights; it reads in
  // kelvin. Many laptops have one, many desktops none.
  PDH_HQUERY q = nullptr;
  if (PdhOpenQueryW(nullptr, 0, &q) != ERROR_SUCCESS) return -1.0;
  PDH_HCOUNTER c = nullptr;
  double best = -1.0;
  if (PdhAddEnglishCounterW(q, L"\\Thermal Zone Information(*)\\Temperature", 0, &c) == ERROR_SUCCESS &&
      PdhCollectQueryData(q) == ERROR_SUCCESS) {
    DWORD size = 0, items = 0;
    PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &size, &items, nullptr);
    std::vector<unsigned char> buf(size);
    auto* arr = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
    if (size > 0 && PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &size, &items, arr) == ERROR_SUCCESS)
      for (DWORD i = 0; i < items; ++i) {
        const double k = arr[i].FmtValue.doubleValue;
        if (k > 273.0 && k < 400.0) best = std::max(best, k - 273.15);
      }
  }
  PdhCloseQuery(q);
  return best;
#elif defined(__APPLE__)
  return -1.0;
#else
  double best = -1.0, any = -1.0;
  for (const auto& z : entries("/sys/class/thermal", "thermal_zone")) {
    const double t = readMilli(z + "/temp");
    if (t <= 0.0 || t > 130.0) continue;
    any = std::max(any, t);
    if (namesProcessor(readLine(z + "/type"))) best = std::max(best, t);
  }
  for (const auto& h : entries("/sys/class/hwmon", "hwmon")) {
    if (!namesProcessor(readLine(h + "/name"))) continue;
    for (const auto& in : entries(h, "temp"))
      if (in.size() > 6 && in.compare(in.size() - 6, 6, "_input") == 0) {
        const double t = readMilli(in);
        if (t > 0.0 && t <= 130.0) best = std::max(best, t);
      }
  }
  return best >= 0.0 ? best : any;
#endif
}

std::string conditionsWarning(int busy, double tempC) {
  std::string s;
  if (busy >= kBusyWarnPercent)
    s += "Other programs use " + std::to_string(busy) +
         "% of the processor: close web browsers and other heavy programs, then check again.";
  if (tempC >= kHotWarnC) {
    char t[160];
    std::snprintf(t, sizeof t,
                  "The processor is at %.0f \xC2\xB0" "C: a hot processor slows down, and the numbers can read low.",
                  tempC);
    if (!s.empty()) s += " ";
    s += t;
  }
  return s;
}

std::string describeConditions(int busy, double tempC) {
  std::string s = busy >= 0 ? std::to_string(busy) + "% busy" : "load unknown";
  if (tempC >= 0.0) {
    char t[32];
    std::snprintf(t, sizeof t, ", %.0f \xC2\xB0" "C", tempC);
    s += t;
  }
  return s;
}

int onBatteryOrSaving() {
#if defined(_WIN32)
  SYSTEM_POWER_STATUS st{};
  if (!GetSystemPowerStatus(&st)) return -1;
  if (st.SystemStatusFlag == 1) return 1;  // battery saver on
  if (st.ACLineStatus == 0) return 1;
  if (st.ACLineStatus == 1) return 0;
  return -1;
#elif defined(__linux__) && !defined(__ANDROID__)
  bool battery = false, mains = false, online = false;
  std::error_code ec;
  for (const auto& e : std::filesystem::directory_iterator("/sys/class/power_supply", ec)) {
    std::ifstream t(e.path() / "type");
    std::string type;
    std::getline(t, type);
    if (type == "Battery") battery = true;
    if (type == "Mains") {
      mains = true;
      std::ifstream o(e.path() / "online");
      int v = 0;
      if (o >> v && v == 1) online = true;
    }
  }
  if (!battery || !mains) return battery ? -1 : 0;
  return online ? 0 : 1;
#else
  return -1;
#endif
}

}  // namespace mp
