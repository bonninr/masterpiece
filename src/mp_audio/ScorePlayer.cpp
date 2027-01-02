#include "ScorePlayer.h"

#include <algorithm>
#include <cmath>

namespace mp {

void ScorePlayer::prepare(double sampleRate) {
  if (sampleRate <= 0.0 || sampleRate == sampleRate_) return;
  // The place is counted in samples: the playing goes on from the same one.
  pos_ = static_cast<double>(std::llround(pos_ * sampleRate / sampleRate_));
  sampleRate_ = sampleRate;
}

void ScorePlayer::orderEvents(std::vector<Event>& events) {
  std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
    if (a.seconds != b.seconds) return a.seconds < b.seconds;
    return !a.on && b.on;
  });
}

void ScorePlayer::play(std::vector<Event> events, double fromSeconds, std::array<int, kDirectSlots> direct,
                       std::vector<Hold> holds) {
  const double length = events.empty() ? 0.0 : events.back().seconds;
  {
    const juce::SpinLock::ScopedLockType l(lock_);
    events_.swap(events);
    holds_.swap(holds);
    slots_ = direct;
    startAt_ = std::max(0.0, fromSeconds);
    restart_ = true;
    stopRequested_ = false;
  }
  // The lists replaced are freed here, outside the lock.
  length_.store(length, std::memory_order_release);
  position_.store(std::max(0.0, fromSeconds), std::memory_order_release);
  playing_.store(true, std::memory_order_release);
  active_.store(true, std::memory_order_release);
}

void ScorePlayer::stop() {
  {
    const juce::SpinLock::ScopedLockType l(lock_);
    stopRequested_ = true;
    restart_ = false;
  }
  playing_.store(false, std::memory_order_release);
}

bool ScorePlayer::send(juce::MidiBuffer& midi, int channel, int note, bool on, int offset) {
  if (channel < kFirstDirect) {
    midi.addEvent(on ? juce::MidiMessage::noteOn(channel, note, static_cast<juce::uint8>(100))
                     : juce::MidiMessage::noteOff(channel, note),
                  offset);
    return true;
  }
  if (directCount_ >= static_cast<int>(direct_.size())) return false;
  const int keyboard = slots_[static_cast<size_t>(channel - kFirstDirect)];
  if (keyboard != 0)
    direct_[static_cast<size_t>(directCount_++)] = {keyboard, static_cast<uint8_t>(note), on};
  return true;
}

void ScorePlayer::releaseHeld(juce::MidiBuffer& midi) {
  if (heldCount_ == 0) return;
  for (size_t i = 0; i < held_.size(); ++i)
    if (held_[i] != 0) {
      send(midi, static_cast<int>(i / 128) + 1, static_cast<int>(i % 128), false, 0);
      held_[i] = 0;
    }
  heldCount_ = 0;
}

void ScorePlayer::process(juce::MidiBuffer& midi, int numSamples) {
  if (!active_.load(std::memory_order_acquire) || numSamples <= 0) return;
  const juce::SpinLock::ScopedTryLockType tl(lock_);
  if (!tl.isLocked()) return;

  if (stopRequested_) {
    releaseHeld(midi);
    stopRequested_ = false;
    active_.store(false, std::memory_order_release);
    return;
  }
  if (restart_) {
    // From the top or from another place: what the last start held goes up
    // first, as note-offs at the start of this block.
    releaseHeld(midi);
    restart_ = false;
    pos_ = static_cast<double>(std::llround(startAt_ * sampleRate_));
    index_ = static_cast<size_t>(
        std::lower_bound(events_.begin(), events_.end(), startAt_,
                         [](const Event& e, double t) { return e.seconds < t; }) -
        events_.begin());
    hold_ = 0;
  }

  // Rounded: 0.02 s at 48 kHz is 959.99... in floating point, and sample 960.
  const auto sampleAt = [this](double seconds) { return static_cast<double>(std::llround(seconds * sampleRate_)); };
  // The block covers its length times the speed of the score as written;
  // an event lands in it where that time falls, the speed taken out again.
  // Where a hold begins or ends the speed changes, and the block goes on in
  // a second part.
  const double speed = speed_.load(std::memory_order_relaxed);
  for (int done = 0; done < numSamples;) {
    while (hold_ < holds_.size() && pos_ >= sampleAt(holds_[hold_].to)) ++hold_;
    double pace = speed;
    int samples = numSamples - done;
    double end = pos_ + samples * pace;
    if (hold_ < holds_.size()) {
      const Hold& h = holds_[hold_];
      const double from = sampleAt(h.from);
      const bool within = pos_ >= from;
      if (within) pace = speed / std::max(1.0, h.times);
      end = pos_ + samples * pace;
      if (const double edge = within ? sampleAt(h.to) : from; edge <= end) {
        samples = std::clamp(static_cast<int>(std::ceil((edge - pos_) / pace - 1e-6)), 1, samples);
        end = edge;
      }
    }
    while (index_ < events_.size()) {
      const Event& e = events_[index_];
      const double at = sampleAt(e.seconds);
      if (at >= end) break;
      const int offset =
          done + static_cast<int>(std::clamp<int64_t>(std::llround((at - pos_) / pace), 0, samples - 1));
      const int ch = std::clamp<int>(e.channel, 1, kFirstDirect + kDirectSlots - 1);
      auto& count = held_[static_cast<size_t>((ch - 1) * 128 + (e.note & 127))];
      if (e.on) {
        if (count == 0) {
          if (!send(midi, ch, e.note & 127, true, offset)) break;
          ++heldCount_;
        }
        if (count < 255) ++count;
      } else if (count > 0) {
        if (count == 1 && !send(midi, ch, e.note & 127, false, offset)) break;
        if (--count == 0) --heldCount_;
      }
      ++index_;
    }
    pos_ = end;
    done += samples;
  }
  position_.store(pos_ / sampleRate_, std::memory_order_release);

  if (index_ >= events_.size()) {
    // The end of the score: a final chord that the file never lets go of is
    // let go here, since an organ pipe does not decay.
    releaseHeld(midi);
    playing_.store(false, std::memory_order_release);
    active_.store(false, std::memory_order_release);
  }
}

} // namespace mp
