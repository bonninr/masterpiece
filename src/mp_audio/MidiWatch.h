// SPDX-License-Identifier: GPL-3.0-only
// The last MIDI messages in and out, for the MIDI monitor (Discussion #1858).
// The threads that receive and send write; the window reads. Neither waits for
// the other: a message overwritten while it is read is skipped. With no window
// open, a message costs one look at a flag.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace mp {

class MidiWatch {
public:
  struct Event {
    std::array<uint8_t, 3> data{};
    int size = 0;     // of the whole message, a system exclusive's too
    int device = 0;   // in: the device's id; out: the port's place + 1, 0 for every port
    bool out = false;
    uint32_t ms = 0;  // when, on the millisecond counter
  };
  static constexpr uint32_t kSlots = 1024;

  void setOn(bool on) { on_.store(on, std::memory_order_relaxed); }
  bool on() const { return on_.load(std::memory_order_relaxed); }

  void add(const juce::MidiMessage& m, int device, bool out) {
    if (!on()) return;
    const uint8_t* d = m.getRawData();
    const int size = m.getRawDataSize();
    // The clock and the sign of life some consoles send without end.
    if (size < 1 || d[0] == 0xF8 || d[0] == 0xFE) return;
    uint64_t packed = 0;
    for (int i = 0; i < 3 && i < size; ++i) packed |= static_cast<uint64_t>(d[i]) << (8 * i);
    packed |= static_cast<uint64_t>(std::min(size, 0xFFFF)) << 24;
    packed |= static_cast<uint64_t>(device & 0xFFFF) << 40;
    packed |= static_cast<uint64_t>(out ? 1 : 0) << 56;
    const uint32_t n = next_.fetch_add(1, std::memory_order_relaxed);
    Slot& s = slots_[n % kSlots];
    s.stamp.store(0, std::memory_order_seq_cst);
    s.packed.store(packed, std::memory_order_seq_cst);
    s.stamp.store(static_cast<uint64_t>(juce::Time::getMillisecondCounter()) << 32 | (n | kWritten), std::memory_order_seq_cst);
  }

  uint32_t position() const { return next_.load(std::memory_order_acquire); }

  // The messages since `from`, oldest first; `from` moves past them.
  void read(uint32_t& from, std::vector<Event>& into) const {
    const uint32_t end = position();
    if (end - from > kSlots) from = end - kSlots;
    for (; from != end; ++from) {
      const Slot& s = slots_[from % kSlots];
      const uint64_t before = s.stamp.load(std::memory_order_seq_cst);
      const uint64_t packed = s.packed.load(std::memory_order_seq_cst);
      if (before != s.stamp.load(std::memory_order_seq_cst)) continue;
      // Not written yet: the next look has it. Written over since: gone.
      const auto later = static_cast<int32_t>((static_cast<uint32_t>(before) << 1) - (from << 1));
      if (before == 0 || later < 0) return;
      if (later > 0) continue;
      Event e;
      for (int i = 0; i < 3; ++i) e.data[static_cast<size_t>(i)] = static_cast<uint8_t>(packed >> (8 * i));
      e.size = static_cast<int>((packed >> 24) & 0xFFFF);
      e.device = static_cast<int>((packed >> 40) & 0xFFFF);
      e.out = ((packed >> 56) & 1) != 0;
      e.ms = static_cast<uint32_t>(before >> 32);
      into.push_back(e);
    }
  }

private:
  // Set in every stamp, so that none written reads as the empty 0.
  static constexpr uint32_t kWritten = 0x80000000u;
  struct Slot {
    std::atomic<uint64_t> stamp{0}, packed{0};
  };
  std::array<Slot, kSlots> slots_{};
  std::atomic<uint32_t> next_{0};
  std::atomic<bool> on_{false};
};

}  // namespace mp
