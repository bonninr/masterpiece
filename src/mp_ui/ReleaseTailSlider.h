// The release tail's fader (#1783): any length from 50 ms to 5 s, and Max at
// the far right. The travel is logarithmic, the same distance for each
// doubling, so 100 ms and 4 s are both easy to set.
#pragma once

#include "../mp_audio/MasterpieceProcessor.h"

#include <cmath>
#include <juce_gui_basics/juce_gui_basics.h>

namespace mp::ui {

class ReleaseTailSlider : public juce::Slider {
public:
  static constexpr double kShortest = MasterpieceProcessor::kReleaseTailMinMs;
  static constexpr double kLongest = MasterpieceProcessor::kReleaseTailMaxMs;
  // One past the longest length stands for Max.
  static constexpr double kWhole = kLongest + 1.0;

  ReleaseTailSlider() : juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight) {
    setNormalisableRange(juce::NormalisableRange<double>(
        kShortest, kWhole, [](double, double, double p) { return valueAt(p); },
        [](double, double, double v) { return travelOf(v); },
        [](double, double, double v) { return std::round(juce::jlimit(kShortest, kWhole, v)); }));
    setTextBoxStyle(juce::Slider::TextBoxRight, false, 80, 22);
    setDoubleClickReturnValue(true, kWhole);
    // The tab scrolls: the wheel moves the page over this row.
    setScrollWheelEnabled(false);
    textFromValueFunction = [](double v) {
      return v > kLongest ? TRANS("Max") : TRANS("%1 ms").replace("%1", juce::String(juce::roundToInt(v)));
    };
    valueFromTextFunction = [this](const juce::String& t) { return typed(t, getValue()); };
  }

  // 0 is Max, as the engine and the settings file have it.
  int ms() const { return getValue() > kLongest ? 0 : juce::roundToInt(getValue()); }
  void setMs(int ms) { setValue(ms > 0 ? ms : kWhole, juce::dontSendNotification); }

  // "800", "800 ms", "2.5 s" or "Max"; anything else leaves it where it was.
  // A bare number up to 5 is seconds: no tail is that few milliseconds.
  static double typed(const juce::String& text, double now) {
    const auto t = text.trim().toLowerCase().replaceCharacter(',', '.');
    if (t == TRANS("Max").toLowerCase() || t == "max") return kWhole;
    if (!t.containsAnyOf("0123456789")) return now;
    const double n = t.getDoubleValue();
    const bool seconds = !t.endsWith("ms") && (t.endsWithChar('s') || n <= kLongest / 1000.0);
    return juce::jlimit(kShortest, kLongest, seconds ? n * 1000.0 : n);
  }

  static double valueAt(double p) {
    if (p > (1.0 + kTravel) / 2.0) return kWhole;
    return kShortest * std::pow(kLongest / kShortest, juce::jlimit(0.0, 1.0, p / kTravel));
  }
  static double travelOf(double v) {
    if (v > kLongest) return 1.0;
    return kTravel * std::log(juce::jmax(v, kShortest) / kShortest) / std::log(kLongest / kShortest);
  }

protected:
  // A drag lands on round lengths; a typed length is kept as typed.
  double snapValue(double v, DragMode mode) override {
    if (mode == notDragging || v > kLongest) return v;
    const double step = v < 200.0 ? 10.0 : v < 1000.0 ? 50.0 : 100.0;
    return std::round(v / step) * step;
  }

private:
  static constexpr double kTravel = 0.95;  // the rest of the way is Max
};

}  // namespace mp::ui
