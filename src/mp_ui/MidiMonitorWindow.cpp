// SPDX-License-Identifier: GPL-3.0-only
#include "MidiMonitorWindow.h"

#include <algorithm>

#include "Mobile.h"
#include "Styles.h"

namespace mp::ui {

namespace {

const juce::Colour kBackground(0xff15171c);
const juce::Colour kTrack(0xff2a2f3a);
const juce::Colour kDim(0xff8a93a3);
const juce::Colour kText(0xffe6e8ec);
const juce::Colour kRange(0xff4a5568);
const juce::Colour kValue(0xff5cc77a);
const juce::Colour kOut(0xffe0a050);

constexpr int kRow = 24;
constexpr size_t kMostLines = 500;
constexpr size_t kMostControls = 200;

int statusOf(const MidiWatch::Event& e) { return e.data[0] < 0xF0 ? e.data[0] & 0xF0 : e.data[0]; }
int channelOf(const MidiWatch::Event& e) { return e.data[0] < 0xF0 ? (e.data[0] & 0x0F) + 1 : 0; }

// A pedal or knob: control changes, the pitch wheel and channel pressure.
bool isControl(const MidiWatch::Event& e) {
  const int s = statusOf(e);
  return s == 0xB0 || s == 0xE0 || s == 0xD0;
}
int valueOf(const MidiWatch::Event& e) {
  switch (statusOf(e)) {
    case 0xE0: return e.data[1] | e.data[2] << 7;
    case 0xD0: return e.data[1];
    default: return e.data[2];
  }
}
// The same control of the same device, in the same direction.
bool sameControl(const MidiWatch::Event& a, const MidiWatch::Event& b) {
  return a.out == b.out && a.device == b.device && a.data[0] == b.data[0] && isControl(a) &&
         (statusOf(a) != 0xB0 || a.data[1] == b.data[1]);
}

juce::String nameOf(const MidiWatch::Event& e) {
  const auto note = [&e] {
    return juce::MidiMessage::getMidiNoteName(e.data[1], true, true, 4) + " (" + juce::String(e.data[1]) + ")";
  };
  switch (statusOf(e)) {
    case 0x80: return TRANS("Note off") + " " + note();
    case 0x90: return (e.data[2] == 0 ? TRANS("Note off") : TRANS("Note on")) + " " + note();
    case 0xA0: return TRANS("Key pressure") + " " + note();
    case 0xB0: return TRANS("Control change") + " " + juce::String(e.data[1]);
    case 0xC0: return TRANS("Program change") + " " + juce::String(e.data[1]);
    case 0xD0: return TRANS("Channel pressure");
    case 0xE0: return TRANS("Pitch bend");
    case 0xF0: return TRANS("System exclusive, %1 bytes").replace("%1", juce::String(e.size));
    default: return juce::String::toHexString(static_cast<int>(e.data[0])).toUpperCase();
  }
}
bool hasValue(const MidiWatch::Event& e) {
  const int s = statusOf(e);
  return isControl(e) || s == 0x90 || s == 0xA0 || s == 0x80;
}

}  // namespace

MidiMonitorPanel::MidiMonitorPanel(MasterpieceProcessor& p) : proc_(p) {
  setOpaque(true);
  for (auto* title : {&controlTitle_, &lineTitle_}) {
    title->setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)));
    title->setColour(juce::Label::textColourId, kText);
    addAndMakeVisible(title);
  }
  controlTitle_.setText(TRANS("Pedals and knobs"), juce::dontSendNotification);
  lineTitle_.setText(TRANS("Messages"), juce::dontSendNotification);

  controlRows_.count = [this] { return controlCount(); };
  controlRows_.draw = [this](int row, juce::Graphics& g, int w, int h) {
    if (row < 0 || row >= controlCount()) return;
    const auto& c = controls_[static_cast<size_t>(row)];
    auto r = juce::Rectangle<int>(w, h).reduced(6, 2);
    g.setFont(juce::FontOptions(13.0f));
    g.setColour(tone(kText));
    g.drawText(juce::String(c.value), r.removeFromRight(52), juce::Justification::centredRight);
    g.setColour(tone(kDim));
    g.drawText(juce::String(c.low) + " - " + juce::String(c.high), r.removeFromRight(100), juce::Justification::centredRight);
    auto bar = r.removeFromRight(juce::jmax(80, w / 4)).reduced(8, 6).toFloat();
    g.setColour(tone(c.last.out ? kOut : kText));
    g.drawText(nameOf(c.last), r.removeFromLeft(r.getWidth() * 2 / 5), juce::Justification::centredLeft);
    g.setColour(tone(kDim));
    g.drawText(TRANS("Channel %1").replace("%1", juce::String(channelOf(c.last))) + "  " + deviceOf(c.last), r,
               juce::Justification::centredLeft);
    // The whole travel, the part of it seen, and where it is.
    const auto at = [&](int v) { return bar.getX() + bar.getWidth() * static_cast<float>(v) / static_cast<float>(c.most); };
    g.setColour(tone(kTrack));
    g.fillRoundedRectangle(bar, 2.0f);
    g.setColour(tone(kRange));
    g.fillRect(juce::Rectangle<float>::leftTopRightBottom(at(c.low), bar.getY(), at(c.high), bar.getBottom()));
    g.setColour(tone(kValue));
    g.fillRect(juce::Rectangle<float>(4.0f, bar.getHeight() + 6.0f).withCentre({at(c.value), bar.getCentreY()}));
  };
  lineRows_.count = [this] { return lineCount(); };
  lineRows_.draw = [this](int row, juce::Graphics& g, int w, int h) {
    if (row < 0 || row >= lineCount()) return;
    const auto& l = lines_[static_cast<size_t>(row)];
    auto r = juce::Rectangle<int>(w, h).reduced(6, 2);
    g.setFont(juce::FontOptions(13.0f));
    g.setColour(tone(kDim));
    g.drawText(l.time, r.removeFromLeft(96), juce::Justification::centredLeft);
    g.setColour(tone(l.event.out ? kOut : kValue));
    g.drawText(l.event.out ? TRANS("Out") : TRANS("In"), r.removeFromLeft(44), juce::Justification::centredLeft);
    g.setColour(tone(kText));
    g.drawText(l.count > 1 ? "x " + juce::String(l.count) : juce::String(), r.removeFromRight(56), juce::Justification::centredRight);
    g.drawText(hasValue(l.event) ? juce::String(valueOf(l.event)) : juce::String(), r.removeFromRight(52),
               juce::Justification::centredRight);
    g.drawText(nameOf(l.event), r.removeFromLeft(r.getWidth() / 2), juce::Justification::centredLeft);
    g.setColour(tone(kDim));
    const int channel = channelOf(l.event);
    g.drawText((channel > 0 ? TRANS("Channel %1").replace("%1", juce::String(channel)) + "  " : juce::String()) + deviceOf(l.event), r,
               juce::Justification::centredLeft);
  };
  controlList_.setModel(&controlRows_);
  lineList_.setModel(&lineRows_);
  for (auto* list : {&controlList_, &lineList_}) {
    list->setRowHeight(kRow);
    list->setColour(juce::ListBox::backgroundColourId, juce::Colour(0xff1b1e25));
    addAndMakeVisible(list);
  }
  addAndMakeVisible(pause_);
  addAndMakeVisible(clear_);
  clear_.onClick = [this] { clear(); };
  setSize(720, 560);
  next_ = proc_.midiWatch().position();
  startTimerHz(20);
}

MidiMonitorPanel::~MidiMonitorPanel() {
  proc_.midiWatch().setOn(false);
  controlList_.setModel(nullptr);
  lineList_.setModel(nullptr);
}

void MidiMonitorPanel::timerCallback() {
  const bool showing = isShowing();
  if (showing != proc_.midiWatch().on()) {
    proc_.midiWatch().setOn(showing);
    next_ = proc_.midiWatch().position();
  }
  if (showing) look();
}

void MidiMonitorPanel::look() {
  std::vector<MidiWatch::Event> events;
  proc_.midiWatch().read(next_, events);
  if (events.empty() || pause_.getToggleState()) return;
  for (const auto& e : events) take(e);
  controlList_.updateContent();
  lineList_.updateContent();
  controlList_.repaint();
  lineList_.repaint();
}

void MidiMonitorPanel::take(const MidiWatch::Event& e) {
  if (isControl(e)) {
    const int v = valueOf(e);
    const auto it = std::find_if(controls_.begin(), controls_.end(), [&e](const Control& c) { return sameControl(c.last, e); });
    if (it != controls_.end()) {
      it->last = e;
      it->value = v;
      it->low = std::min(it->low, v);
      it->high = std::max(it->high, v);
    } else if (controls_.size() < kMostControls) {
      controls_.push_back({e, v, v, v, statusOf(e) == 0xE0 ? 16383 : 127});
    }
  }
  const auto ago = juce::RelativeTime::milliseconds(static_cast<int>(juce::Time::getMillisecondCounter() - e.ms));
  const auto when = juce::Time::getCurrentTime() - ago;
  const auto time = when.formatted("%H:%M:%S") + "." + juce::String(when.getMilliseconds()).paddedLeft('0', 3);
  if (!lines_.empty() && sameControl(lines_.front().event, e)) {
    lines_.front().event = e;
    lines_.front().time = time;
    ++lines_.front().count;
    return;
  }
  lines_.push_front({e, time, 1});
  if (lines_.size() > kMostLines) lines_.pop_back();
}

juce::String MidiMonitorPanel::deviceOf(const MidiWatch::Event& e) const {
  if (e.out) return e.device > 0 ? proc_.midiOutLabel(e.device - 1) : juce::String();
  return juce::String::fromUTF8(proc_.midiDevices().nameFor(e.device).c_str());
}

juce::String MidiMonitorPanel::controlText(int row) const {
  const auto& c = controls_[static_cast<size_t>(row)];
  return nameOf(c.last) + ": " + juce::String(c.value) + ", " + juce::String(c.low) + " - " + juce::String(c.high);
}

juce::String MidiMonitorPanel::lineText(int row) const {
  const auto& l = lines_[static_cast<size_t>(row)];
  return (l.event.out ? "out " : "in ") + nameOf(l.event) + (hasValue(l.event) ? " = " + juce::String(valueOf(l.event)) : juce::String()) +
         (l.count > 1 ? " x " + juce::String(l.count) : juce::String());
}

void MidiMonitorPanel::clear() {
  controls_.clear();
  lines_.clear();
  controlList_.updateContent();
  lineList_.updateContent();
  repaint();
}

void MidiMonitorPanel::paint(juce::Graphics& g) { g.fillAll(tone(kBackground)); }

void MidiMonitorPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  auto top = r.removeFromTop(kMobile ? 44 : 28);
  clear_.setBounds(top.removeFromRight(100));
  top.removeFromRight(8);
  pause_.setBounds(top.removeFromRight(110));
  controlTitle_.setBounds(top);
  r.removeFromTop(6);
  controlList_.setBounds(r.removeFromTop(r.getHeight() * 2 / 5));
  r.removeFromTop(8);
  lineTitle_.setBounds(r.removeFromTop(24));
  r.removeFromTop(4);
  lineList_.setBounds(r);
}

MidiMonitorWindow::MidiMonitorWindow(MasterpieceProcessor& p)
    : juce::DocumentWindow(TRANS("MIDI monitor"), kBackground, juce::DocumentWindow::closeButton) {
  setUsingNativeTitleBar(true);
  setContentOwned(new MidiMonitorPanel(p), true);
  setResizable(true, false);
  setResizeLimits(420, 320, 2000, 2000);
  fitToScreen(*this);
}

void MidiMonitorWindow::closeButtonPressed() { showFloating(*this, false, false); }

}  // namespace mp::ui
