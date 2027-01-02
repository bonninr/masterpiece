// A controller on its way from one value to the next, to tell a pedal from a
// button: a pedal goes through every value between its ends, and a control
// that acts once a press is pressed once by it.
#pragma once

#include <cstdlib>

namespace mp {

class MovingController {
public:
  static constexpr double kMovingMs = 250.0;

  // Takes the next value, come at `nowMs`. The value it comes from while the
  // controller is on its way, else -1: a press of its own, or back at 0.
  int next(int value, double nowMs) {
    const int before = value_;
    const bool close = nowMs - atMs_ < kMovingMs;
    int from = -1;
    if (value <= 0) {
      run_ = 0;
      pedal_ = false;
    } else if (before > 0 && value != before) {
      // Values one after another on one side: a pedal. It may rest on the way,
      // where a button that sends 1 and 2 by turns is pressed again.
      const bool up = value > before;
      run_ = !close ? 0 : up == up_ ? run_ + 1 : 1;
      up_ = up;
      pedal_ = pedal_ || run_ >= 3;
      if (close || (pedal_ && std::abs(value - before) < 16)) from = before;
    } else if (before > 0 && pedal_) {
      from = before;
    }
    value_ = value;
    atMs_ = nowMs;
    return from;
  }

  double movedAtMs() const { return atMs_; }

private:
  int value_ = 0;
  int run_ = 0;  // moves in one direction, close together
  bool up_ = false;
  bool pedal_ = false;
  double atMs_ = 0.0;
};

} // namespace mp
