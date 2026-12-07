#pragma once
// The conditions a performance measurement holds for: how busy the
// processor is with other programs, and how warm it is. A busy or hot
// processor gives fewer voices, so a check run under either reads low.
#include <cstdint>
#include <string>

namespace mp {

// Processor time in use across all cores between begin() and percent():
// 0 to 100, or -1 where the system does not say.
class ProcessorBusy {
public:
  void begin();
  int percent() const;

private:
  uint64_t busy_ = 0, total_ = 0;
  bool ok_ = false;
};

// The processor's temperature in °C, the warmest sensor that names it;
// -1 where the system gives none (macOS, most phones, Windows without a
// thermal zone counter).
double processorTemperatureC();

// 1 when the computer runs on battery or saves power, 0 on mains power, -1
// where the system does not say (macOS, phones). Either way the processor
// can run slower than on mains power, and the numbers change once plugged in.
int onBatteryOrSaving();

// Above these, the check warns that its numbers can read low.
constexpr int kBusyWarnPercent = 20;
constexpr double kHotWarnC = 80.0;

// What the check says about the conditions, empty when they are good:
// "Other programs use 35% of the processor." / "The processor is at 86 °C."
std::string conditionsWarning(int busyPercent, double temperatureC);
// "4% busy, 52 °C", for the log and the last check's line.
std::string describeConditions(int busyPercent, double temperatureC);

}  // namespace mp
