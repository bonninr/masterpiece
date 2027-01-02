// A pad controller in software, for tests (#1763). Its pads press into the
// program as the device sends them, and it keeps the lights the program
// sends back as the device shows them, read by the rules of its device file:
// a note or a controller per pad, the lamp channel, the channels that flash
// and pulse a colour, the palette, and the SysEx that hands the program the
// lights. The makers publish these messages (the Launchpad's programmer's
// reference); the device files hold them.
#pragma once

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_control/DeviceProfile.h"

#include <algorithm>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace mp::test {

class DeviceSim {
public:
  enum class Light { Static, Flash, Pulse };
  struct Lamp {
    int value = 0;  // 0 dark
    Light light = Light::Static;
  };

  // deviceId 0 sends as the host's merged input; another id, as that input.
  DeviceSim(MasterpieceProcessor& proc, const DeviceProfile& profile, int deviceId = 0)
      : proc_(proc), profile_(profile), deviceId_(deviceId) {
    proc_.outgoingProbe = [this](const juce::MidiBuffer& b) {
      for (const auto meta : b) take(meta.getMessage());
    };
  }
  ~DeviceSim() { proc_.outgoingProbe = nullptr; }
  DeviceSim(const DeviceSim&) = delete;
  DeviceSim& operator=(const DeviceSim&) = delete;

  const DeviceProfile& profile() const { return profile_; }
  const DevicePad* pad(int row, int col) const { return profile_.padAt(row, col); }

  // A pad goes down or comes up: a Note On at 127 and a Note Off, or a
  // controller at 127 and at 0, as the device sends them.
  void press(int row, int col, bool down) {
    const DevicePad* p = pad(row, col);
    if (p == nullptr) return;
    const juce::MidiMessage msg =
        p->kind == MidiSourceKind::ControlChange
            ? juce::MidiMessage::controllerEvent(p->channel, p->number, down ? 127 : 0)
            : down ? juce::MidiMessage::noteOn(p->channel, p->number, static_cast<juce::uint8>(127))
                   : juce::MidiMessage::noteOff(p->channel, p->number);
    if (deviceId_ != 0)
      proc_.pushMidi(deviceId_, msg);
    else
      pending_.addEvent(msg, 0);
  }

  // A press and its release, with an audio block after each, as a finger.
  void tap(int row, int col) {
    press(row, col, true);
    block();
    press(row, col, false);
    block();
  }

  // One audio block: the program takes the pending presses and sends lights.
  void block() {
    juce::AudioBuffer<float> buf(2, 256);
    buf.clear();
    juce::MidiBuffer in;
    in.swapWith(pending_);
    proc_.processBlock(buf, in);
  }

  // What a pad shows now.
  Lamp lamp(int row, int col) const {
    const auto it = lamps_.find({row, col});
    return it == lamps_.end() ? Lamp{} : it->second;
  }
  // True once the program has sent the device's setup message (a
  // Launchpad's programmer mode), false again after its release message.
  bool programmer() const { return programmer_; }
  // Messages taken in, for a check that the program spoke at all.
  int heard() const { return heard_; }

  // The device as it looks: its case, each pad in the colour it shows, a
  // flashing pad ringed in white, a pulsing one in grey, and each pad's
  // label, when one is given.
  juce::Image picture(int cell = 56, const std::function<juce::String(const DevicePad&)>& label = {}) const {
    const int gap = cell / 10, edge = cell / 2;
    juce::Image img(juce::Image::RGB, profile_.cols * cell + 2 * edge, profile_.rows * cell + 2 * edge, true);
    juce::Graphics g(img);
    g.fillAll(juce::Colour(0xff15171c));
    g.setColour(juce::Colour(0xff23262d));
    g.fillRoundedRectangle(img.getBounds().toFloat().reduced(4.0f), static_cast<float>(cell) * 0.3f);
    for (const auto& p : profile_.pads) {
      const juce::Rectangle<float> b(static_cast<float>(edge + p.col * cell + gap),
                                     static_cast<float>(edge + p.row * cell + gap),
                                     static_cast<float>(cell - 2 * gap), static_cast<float>(cell - 2 * gap));
      const Lamp l = lamp(p.row, p.col);
      const juce::Colour fill = colourOf(l.value);
      g.setColour(fill);
      if (p.shape == PadShape::Round)
        g.fillEllipse(b.reduced(static_cast<float>(gap)));
      else
        g.fillRoundedRectangle(b, static_cast<float>(cell) * 0.1f);
      if (l.value != 0 && l.light != Light::Static) {
        g.setColour(l.light == Light::Flash ? juce::Colours::white : juce::Colour(0xff9aa0aa));
        g.drawRoundedRectangle(b.expanded(1.5f), static_cast<float>(cell) * 0.12f, 2.0f);
      }
      if (label) {
        const juce::String text = label(p);
        if (text.isNotEmpty()) {
          g.setColour(fill.getPerceivedBrightness() > 0.5f ? juce::Colour(0xff101318) : juce::Colour(0xffd8dce3));
          g.setFont(juce::FontOptions(static_cast<float>(cell) * 0.2f));
          g.drawFittedText(text, b.reduced(2.0f).toNearestInt(), juce::Justification::centred, 3, 0.8f);
        }
      }
    }
    return img;
  }

private:
  juce::Colour colourOf(int value) const {
    if (value <= 0) return juce::Colour(0xff3a3e46);
    if (static_cast<size_t>(value) < profile_.palette.size())
      return juce::Colour(0xff000000u | profile_.palette[static_cast<size_t>(value)]);
    return juce::Colour(0xffd8dce3);
  }

  void take(const juce::MidiMessage& m) {
    ++heard_;
    if (m.isSysEx()) {
      const auto* raw = m.getRawData();
      const std::vector<uint8_t> bytes(raw, raw + m.getRawDataSize());
      const auto within = [&bytes](const std::vector<uint8_t>& all) {
        return !all.empty() && std::search(all.begin(), all.end(), bytes.begin(), bytes.end()) != all.end();
      };
      if (within(profile_.init)) programmer_ = true;
      if (within(profile_.release)) programmer_ = false;
      return;
    }
    const int ch = m.getChannel();
    const Light light = profile_.flashChannel != 0 && ch == profile_.flashChannel   ? Light::Flash
                        : profile_.pulseChannel != 0 && ch == profile_.pulseChannel ? Light::Pulse
                                                                                    : Light::Static;
    for (const auto& p : profile_.pads) {
      const bool mine = p.kind == MidiSourceKind::ControlChange
                            ? m.isController() && m.getControllerNumber() == p.number
                            : m.isNoteOnOrOff() && m.getNoteNumber() == p.number;
      if (!mine || (light == Light::Static && ch != p.lampChannelOr())) continue;
      const int value = p.kind == MidiSourceKind::ControlChange ? m.getControllerValue()
                        : m.isNoteOn()                          ? m.getVelocity()
                                                                : 0;
      lamps_[{p.row, p.col}] = Lamp{value, value == 0 ? Light::Static : light};
    }
  }

  MasterpieceProcessor& proc_;
  DeviceProfile profile_;
  int deviceId_ = 0;
  juce::MidiBuffer pending_;
  std::map<std::pair<int, int>, Lamp> lamps_;
  bool programmer_ = false;
  int heard_ = 0;
};

}  // namespace mp::test
