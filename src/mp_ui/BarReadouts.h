// The top bar's live figures (#1746): voices, processor and sample memory. A
// small name over a figure, looked at four times a second; a click opens the
// statistics window.
#pragma once

#include "../mp_audio/LiveStats.h"
#include "../mp_audio/MasterpieceProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <functional>

namespace mp::ui {

class BarReadout : public juce::Component, public juce::SettableTooltipClient, private juce::Timer {
public:
  enum class Kind { Voices, Processor, Memory };
  enum class Tone { Calm, Near, Over };

  BarReadout(MasterpieceProcessor& p, Kind kind) : proc_(p), kind_(kind) {
    setTooltip(kind == Kind::Voices      ? TRANS("Voices sounding now, red at the voice limit. A click opens the statistics")
               : kind == Kind::Processor ? TRANS("The part of its time the slowest audio blocks take, red when one is late. "
                                                 "A click opens the statistics")
                                         : TRANS("Memory the samples of this organ take. A click opens the statistics"));
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
    look();
    startTimerHz(4);
  }
  ~BarReadout() override { follow(false); }

  std::function<void()> onOpen;
  const juce::String& text() const { return text_; }
  Tone tone() const { return tone_; }

  static juce::String name(Kind kind) {
    return kind == Kind::Voices ? TRANS("Voices") : kind == Kind::Processor ? TRANS("Processor") : TRANS("Memory");
  }
  static Tone voicesTone(int sounding, int limit) {
    return limit <= 0 || sounding < limit * 9 / 10 ? Tone::Calm : sounding < limit ? Tone::Near : Tone::Over;
  }

  // One look at the figure, as the timer takes.
  void look() {
    juce::String text;
    Tone tone = Tone::Calm;
    if (kind_ == Kind::Voices) {
      const int sounding = proc_.soundingVoices(), held = proc_.autoVoiceCap();
      text = juce::String(sounding);
      tone = voicesTone(sounding, held > 0 ? held : proc_.voicePool());
    } else if (kind_ == Kind::Memory) {
      const double mb = std::max(0.0, static_cast<double>(proc_.sampleLibrary().residentBytes())) / 1048576.0;
      text = mb < 1000.0 ? juce::String(juce::roundToInt(mb)) + " MB" : juce::String(mb / 1024.0, 1) + " GB";
    } else {
      auto blocks = proc_.liveReading().blocks;
      const auto now = blocks;
      for (size_t b = 0; b < blocks.size(); ++b) blocks[b] -= seen_[b];
      seen_ = now;
      const double slowest = loadPercentile(blocks, 0.99);
      text = slowest > 100.0 ? juce::String(">100 %") : juce::String(juce::roundToInt(slowest)) + " %";
      tone = slowest > 100.0 ? Tone::Over : slowest >= 75.0 ? Tone::Near : Tone::Calm;
    }
    if (text == text_ && tone == tone_) return;
    text_ = text;
    tone_ = tone;
    repaint();
  }

  void paint(juce::Graphics& g) override {
    auto r = getLocalBounds().reduced(4, 1);
    g.setColour(juce::Colour(0xff8f99a8));
    g.setFont(juce::Font(juce::FontOptions(10.5f)));
    g.drawText(name(kind_), r.removeFromTop(r.getHeight() * 2 / 5), juce::Justification::centredBottom, false);
    g.setColour(tone_ == Tone::Over ? juce::Colour(0xffff6b5e) : tone_ == Tone::Near ? juce::Colour(0xffffc04d) : juce::Colour(0xffe6eaf0));
    g.setFont(juce::Font(juce::FontOptions(14.0f)).boldened());
    g.drawText(text_, r, juce::Justification::centred, false);
  }
  void mouseUp(const juce::MouseEvent& e) override {
    if (e.mods.isLeftButtonDown() && getLocalBounds().contains(e.getPosition()) && onOpen) onOpen();
  }
  void visibilityChanged() override { follow(isVisible()); }

private:
  void timerCallback() override { look(); }
  // The engine times its blocks only while somebody looks.
  void follow(bool on) {
    if (kind_ != Kind::Processor || on == following_) return;
    following_ = on;
    proc_.setLiveStats(on);
    seen_ = proc_.liveReading().blocks;
  }
  MasterpieceProcessor& proc_;
  const Kind kind_;
  juce::String text_;
  Tone tone_ = Tone::Calm;
  bool following_ = false;
  std::array<int64_t, kLoadBuckets> seen_{};
};

}  // namespace mp::ui
