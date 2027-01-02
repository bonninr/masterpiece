// The lamps of a console as the program sends them, for the tests of lamps.
#pragma once

#include "SmallOrgan.h"

#ifdef MP_TEST_HAS_AUDIO

#include <map>
#include <string>
#include <utility>

namespace mp::test {

// What a console was sent: the value each of its notes and controllers shows,
// and the messages in their order.
class Lamps {
public:
  void take(const juce::MidiBuffer& sent) {
    for (const auto meta : sent) {
      const auto m = meta.getMessage();
      if (m.isSysEx()) {
        log_ += " message";
      } else if (m.isNoteOnOrOff()) {
        show({MidiSourceKind::Note, m.getNoteNumber()}, m.isNoteOn() ? m.getVelocity() : 0);
      } else if (m.isController()) {
        show({MidiSourceKind::ControlChange, m.getControllerNumber()}, m.getControllerValue());
      }
    }
  }
  // 0 is dark, -1 was never sent.
  int of(int number, MidiSourceKind kind = MidiSourceKind::Note) const {
    const auto it = shown_.find({kind, number});
    return it == shown_.end() ? -1 : it->second;
  }
  // Since forget(): how often this one was sent, and every message.
  int sent(int number, MidiSourceKind kind = MidiSourceKind::Note) const {
    const auto it = count_.find({kind, number});
    return it == count_.end() ? 0 : it->second;
  }
  const std::string& log() const { return log_; }
  void forget() {
    count_.clear();
    log_.clear();
  }

private:
  using Lamp = std::pair<MidiSourceKind, int>;
  void show(Lamp lamp, int value) {
    shown_[lamp] = value;
    ++count_[lamp];
    log_ += (lamp.first == MidiSourceKind::Note ? " " : " c") + std::to_string(lamp.second) + "=" + std::to_string(value);
  }
  std::map<Lamp, int> shown_, count_;
  std::string log_;
};

// The program with a console that shows its lamps: 127 is lit, 0 dark.
struct Lit : Hands {
  Lit(const juce::File& odf, OrganNetwork::Kind network) : Hands(odf, network) {
    proc.outgoingProbe = [this](const juce::MidiBuffer& sent) { lamps.take(sent); };
    proc.setMidiFeedbackValues(127, 0);
    proc.setMidiFeedbackEnabled(true);
  }
  ~Lit() { proc.outgoingProbe = nullptr; }
  Lamps lamps;
};

}  // namespace mp::test

#endif
