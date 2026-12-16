// The voice limit that follows the computer (#1388). Each audio block's
// render time, against the time the block lasts, says whether the machine
// keeps up: past kHighPermille the limit comes down below the voices
// sounding, and the engine's next notes take the place of release tails
// first (VoiceEngine::allocateVoice). Calm for kCalmBlocks in a row below
// kLowPermille, it goes back up a step at a time, to the player's own limit.
//
// Also the polyphony this computer holds with this organ: the most voices
// sounding in a block rendered with the margin kept.
//
// Audio thread only; no allocation, no locks. JUCE-free, for the fast tests.
#pragma once

#include <algorithm>

namespace mp {

class AutoVoiceLimit {
public:
  static constexpr int kHighPermille = 850;  // a block this full of its time: lower
  static constexpr int kLowPermille = 600;   // below this, the margin is back
  static constexpr int kCalmBlocks = 200;    // about a second at 256 frames
  static constexpr int kHoldBlocks = 20;     // after lowering, before lowering again
  static constexpr int kFloor = 64;          // what one key of a large organ sounds

  void setOn(bool on) {
    on_ = on;
    if (!on) cap_ = 0;
  }
  bool on() const { return on_; }
  // Back to nothing learned: at an organ load.
  void reset() {
    cap_ = 0;
    calm_ = 0;
    hold_ = 0;
    safe_ = 0;
  }

  // One block: how full of its time it was, in thousandths, and the voices
  // that sounded. `ceiling` is the player's limit. The limit to apply, 0 for
  // the player's own.
  int onBlock(int permille, int voices, int ceiling) {
    if (permille < kHighPermille) safe_ = std::max(safe_, voices);
    if (!on_ || ceiling <= 0) return cap_ = 0;
    if (hold_ > 0) --hold_;
    if (permille >= kHighPermille) {
      calm_ = 0;
      const int now = cap_ > 0 ? cap_ : ceiling;
      const int target = std::max(kFloor, std::min(now, voices) * 85 / 100);
      if (hold_ == 0 && target < now) {
        cap_ = target;
        hold_ = kHoldBlocks;
      }
      return cap_;
    }
    if (cap_ == 0 || permille >= kLowPermille) {
      calm_ = 0;
      return cap_;
    }
    if (++calm_ >= kCalmBlocks) {
      calm_ = 0;
      cap_ += std::max(8, ceiling / 20);
      if (cap_ >= ceiling) cap_ = 0;
    }
    return cap_;
  }

  // The limit in force, 0 while it is the player's own.
  int cap() const { return cap_; }
  // The most voices a block rendered with the margin kept.
  int safeVoices() const { return safe_; }

private:
  bool on_ = false;
  int cap_ = 0;
  int calm_ = 0;
  int hold_ = 0;
  int safe_ = 0;
};

}  // namespace mp
