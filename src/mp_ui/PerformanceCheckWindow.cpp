// SPDX-License-Identifier: GPL-3.0-only
#include "PerformanceCheckWindow.h"

#include <algorithm>
#include <map>

#include "Mobile.h"
#include "Panels.h"

namespace mp::ui {

namespace {

const juce::Colour kBackground(0xff15171c);
const juce::Colour kText(0xffe6e8ec);
const juce::Colour kDim(0xff8a93a3);

int64_t nowMs() { return static_cast<int64_t>(juce::Time::getMillisecondCounterHiRes()); }

}  // namespace

ProcessorPerfRig::ProcessorPerfRig(MasterpieceProcessor& p) : proc_(p) {}

std::vector<PerformanceCheck::Option> ProcessorPerfRig::available() {
  using O = PerformanceCheck::Option;
  std::vector<O> out;
  if (simd::detect() != simd::Isa::None) out.push_back(O::Faster);
  if (MasterpieceProcessor::realtimeThreadsSupported()) out.push_back(O::Realtime);
  if (MasterpieceProcessor::usableProcessors() > 1) out.push_back(O::EveryProcessor);
  out.push_back(O::BypassEffects);
  if (MasterpieceProcessor::usableProcessors() > 1) out.push_back(O::QuickSleep);
  return out;
}

PerfSetup ProcessorPerfRig::save() {
  setup_.faster = proc_.fasterEngine();
  setup_.realtime = proc_.realtimeThreads();
  setup_.everyProcessor = proc_.everyProcessor();
  setup_.quickSleep = proc_.quickSleep();
  engine_ = proc_.engineSwitch();
  setup_.bypassEffects = engine_.simpleWavOnly;
  autoVoices_ = proc_.autoVoiceLimit();
  stops_.clear();
  switches_.clear();
  {
    // Read between two blocks: the audio thread rewrites these sets when a
    // stop arrives over MIDI.
    const juce::ScopedLock lock(proc_.getCallbackLock());
    for (const auto& e : proc_.stopList()) stops_.emplace_back(e.stopId, proc_.stopEngaged(e.stopId));
    for (const auto& section : panelSections(proc_))
      for (const auto& el : section.elements)
        if (el.coupler && el.kind == PanelElement::Kind::Switch)
          switches_.emplace_back(el.id, proc_.switchEngaged(el.id));
  }
  // The chord's keys: every manual a player reaches, from the middle out,
  // taken a key of each manual in turn.
  keys_.clear();
  std::map<Id, std::vector<int>> byManual;
  const auto& model = proc_.organModel();
  for (const auto& [id, kb] : model.keyboards) {
    if (!kb.accessibleForInput) continue;
    // A manual's notes: its generated range, or else the notes of its own
    // key switches (Nancy draws every key as a switch and states no range).
    std::vector<int> range;
    for (int i = 0; i < kb.numKeys; ++i) range.push_back(kb.firstMidiNote + i);
    if (range.empty()) {
      for (const auto& [sw, key] : model.keyboardKeys)
        if (key.keyboardId == id) range.push_back(key.midiNote);
      std::sort(range.begin(), range.end());
      range.erase(std::unique(range.begin(), range.end()), range.end());
    }
    if (range.empty()) continue;
    auto& notes = byManual[id];
    const int n = static_cast<int>(range.size());
    const int mid = n / 2;
    for (int step = 0; step < n; ++step) {
      const int i = (step % 2 == 0) ? mid + step / 2 : mid - (step + 1) / 2;
      if (i >= 0 && i < n) notes.push_back(range[static_cast<size_t>(i)]);
    }
  }
  for (size_t i = 0; static_cast<int>(keys_.size()) < kMaxKeys; ++i) {
    bool any = false;
    for (const auto& [id, notes] : byManual)
      if (i < notes.size() && static_cast<int>(keys_.size()) < kMaxKeys) {
        keys_.push_back({id, notes[i]});
        any = true;
      }
    if (!any) break;
  }
  down_ = 0;
  saved_ = true;
  return setup_;
}

void ProcessorPerfRig::fullOrgan() {
  if (autoVoices_) proc_.setAutoVoiceLimit(false);
  for (const auto& [id, on] : stops_)
    if (!on) proc_.setStopEngaged(id, true);
  for (const auto& [id, on] : switches_)
    if (!on) proc_.setSwitchEngaged(id, true);
}

void ProcessorPerfRig::apply(const PerfSetup& s) {
  if (proc_.fasterEngine() != s.faster) proc_.setFasterEngine(s.faster);
  if (proc_.realtimeThreads() != s.realtime && MasterpieceProcessor::realtimeThreadsSupported())
    proc_.setRealtimeThreads(s.realtime);
  if (proc_.everyProcessor() != s.everyProcessor) proc_.setEveryProcessor(s.everyProcessor);
  if (proc_.quickSleep() != s.quickSleep) proc_.setQuickSleep(s.quickSleep);
  auto sw = proc_.engineSwitch();
  if (sw.simpleWavOnly != s.bypassEffects) {
    sw.simpleWavOnly = s.bypassEffects;
    proc_.setEngineSwitch(sw);
  }
}

void ProcessorPerfRig::hold(int keys) {
  keys = std::clamp(keys, 0, keyCount());
  for (; down_ < keys; ++down_) proc_.pressKeyDirect(keys_[static_cast<size_t>(down_)].keyboard,
                                                     keys_[static_cast<size_t>(down_)].note, true);
  for (; down_ > keys; --down_) proc_.pressKeyDirect(keys_[static_cast<size_t>(down_ - 1)].keyboard,
                                                     keys_[static_cast<size_t>(down_ - 1)].note, false);
}

void ProcessorPerfRig::restore() {
  hold(0);
  if (!saved_) return;
  apply(setup_);
  proc_.setEngineSwitch(engine_);
  if (proc_.autoVoiceLimit() != autoVoices_) proc_.setAutoVoiceLimit(autoVoices_);
  const juce::ScopedLock lock(proc_.getCallbackLock());
  for (const auto& [id, on] : switches_)
    if (proc_.switchEngaged(id) != on) proc_.setSwitchEngaged(id, on);
  for (const auto& [id, on] : stops_)
    if (proc_.stopEngaged(id) != on) proc_.setStopEngaged(id, on);
  saved_ = false;
}

// The hottest of the system's thermal zones on Linux, the thermal state on
// macOS; Windows gives none to a program without administrator rights.
std::string ProcessorPerfRig::heat() {
#if JUCE_MAC
  return macThermalState().toStdString();
#elif JUCE_LINUX || JUCE_BSD
  int hottest = 0;
  for (const auto& zone : juce::File("/sys/class/thermal").findChildFiles(juce::File::findDirectories, false, "thermal_zone*"))
    hottest = std::max(hottest, zone.getChildFile("temp").loadFileAsString().trim().getIntValue());
  if (hottest <= 0) return {};
  return (juce::String(hottest / 1000) + juce::String::fromUTF8(" \xc2\xb0C")).toStdString();
#else
  return {};
#endif
}

void ProcessorPerfRig::organChanged() {
  // Another organ's stops and keys: none of them to touch.
  stops_.clear();
  switches_.clear();
  keys_.clear();
  down_ = 0;
}

void applyPerfSetup(MasterpieceProcessor& p, const PerfSetup& s) {
  if (p.fasterEngine() != s.faster) p.setFasterEngine(s.faster);
  if (p.realtimeThreads() != s.realtime && MasterpieceProcessor::realtimeThreadsSupported())
    p.setRealtimeThreads(s.realtime);
  if (p.everyProcessor() != s.everyProcessor) p.setEveryProcessor(s.everyProcessor);
  if (p.quickSleep() != s.quickSleep) p.setQuickSleep(s.quickSleep);
  auto sw = p.engineSwitch();
  if (sw.simpleWavOnly != s.bypassEffects) {
    sw.simpleWavOnly = s.bypassEffects;
    p.setEngineSwitch(sw);
    // The bypass is the organ's setting, kept with it.
    p.saveSettings();
  }
}

namespace {

juce::String optionLabel(const PerformanceCheck::Run& r, const PerfSetup& player) {
  using O = PerformanceCheck::Option;
  const auto onOff = [](bool on) { return juce::String(on ? "on" : "off"); };
  switch (r.option) {
    case O::None: return juce::String("Your settings");
    case O::Faster: return juce::String("Faster engine") + " " + onOff(!player.faster);
    case O::Realtime: return juce::String("Real-time render threads") + " " + onOff(!player.realtime);
    case O::EveryProcessor: return juce::String("Every logical processor") + " " + onOff(!player.everyProcessor);
    case O::BypassEffects: return juce::String("Bypass all effects") + " " + onOff(!player.bypassEffects);
    case O::QuickSleep: return juce::String("Quick sleep") + " " + onOff(!player.quickSleep);
    case O::Best: return juce::String("Best combination");
    case O::Again: return juce::String("Your settings again");
  }
  return {};
}

juce::String endedBy(const PerformanceCheck::Run& r) {
  if (r.late) return juce::String("late block");
  if (r.atLimit) return juce::String("voice limit");
  if (r.reachedTop) return juce::String("every key");
  return juce::String("stopped");
}

juce::String padRight(juce::String s, int width) {
  while (s.length() < width) s << " ";
  return s;
}
juce::String padLeft(juce::String s, int width) {
  while (s.length() < width) s = " " + s;
  return s;
}

}  // namespace

// In English, for an issue.
juce::String perfCheckReport(const MasterpieceProcessor& p, const PerformanceCheck& c) {
  juce::String out;
  out << juce::String("Performance check") << "\n";
  out << juce::String("Organ") << ": " << juce::String::fromUTF8(p.organModel().organName.c_str()) << "\n";
  const auto isa = simd::detect();
  out << juce::String("Computer") << ": " << juce::SystemStats::getOperatingSystemName() << ", "
      << MasterpieceProcessor::usableProcessors() << " " << juce::String("logical processors")
      << (isa != simd::Isa::None ? juce::String(", ") + simd::isaName(isa) : juce::String()) << "\n";
  const double rate = p.getSampleRate();
  const int block = p.getBlockSize();
  if (rate > 0.0 && block > 0)
    out << juce::String("Audio") << ": " << juce::String(rate, 0) << " Hz, " << block << " " << juce::String("frames a block") << " ("
        << juce::String(1000.0 * block / rate, 1) << " ms)\n";
  out << juce::String("Voice limit") << ": " << p.voicePool() << "\n\n";
  const auto& player = c.playerSetup();
  int width = 10;
  for (const auto& r : c.runs()) width = std::max(width, optionLabel(r, player).length() + 2);
  // Speed: each run's processor speed against the first run's.
  const double first = c.runs().empty() ? 0.0 : c.runs().front().speed;
  bool heat = false;
  for (const auto& r : c.runs()) heat = heat || !r.heat.empty();
  out << padRight(juce::String("Setup"), width) << padLeft(juce::String("Voices"), 8) << padLeft(juce::String("Keys"), 6)
      << padLeft(juce::String("Speed"), 7) << (heat ? padLeft(juce::String("Heat"), 10) : juce::String()) << "  "
      << juce::String("Ended by") << "\n";
  for (const auto& r : c.runs()) {
    const juce::String speed = first > 0.0 && r.speed > 0.0
                                   ? juce::String(juce::roundToInt(100.0 * r.speed / first)) + "%"
                                   : juce::String("-");
    out << padRight(optionLabel(r, player), width) << padLeft(juce::String(r.voices), 8)
        << padLeft(juce::String(r.keys), 6) << padLeft(speed, 7)
        << (heat ? padLeft(juce::String::fromUTF8(r.heat.c_str()), 10) : juce::String()) << "  " << endedBy(r)
        << "\n";
  }
  if (const auto* best = c.best()) {
    out << "\n" << juce::String("Best") << ": " << optionLabel(*best, player) << ", " << best->voices << " "
        << juce::String("voices") << "\n";
    out << juce::String(describeSetup(best->setup)) << "\n";
  }
  if (c.cancelled()) out << juce::String("Stopped before the end.") << "\n";
  return out;
}

PerformanceCheckPanel::PerformanceCheckPanel(MasterpieceProcessor& p) : proc_(p), rig_(p) {
  setOpaque(true);
  intro_.setText(TRANS("Plays the loaded organ with every stop and coupler drawn: a chord struck again and "
                       "again, growing until an audio block comes late, with your settings and then with "
                       "each option turned the other way. Turn the volume down first. Your settings and "
                       "registration come back at the end."),
                 juce::dontSendNotification);
  intro_.setColour(juce::Label::textColourId, kText);
  intro_.setJustificationType(juce::Justification::topLeft);
  addAndMakeVisible(intro_);
  status_.setColour(juce::Label::textColourId, kDim);
  addAndMakeVisible(status_);
  start_.setButtonText(TRANS("Start"));
  start_.onClick = [this] {
    if (checking()) stopCheck();
    else startCheck();
  };
  addAndMakeVisible(start_);
  apply_.setButtonText(TRANS("Apply the best settings"));
  apply_.setEnabled(false);
  apply_.onClick = [this] {
    if (check_ == nullptr || check_->running()) return;
    if (const auto* best = check_->best()) {
      applyPerfSetup(proc_, best->setup);
      status_.setText(TRANS("Applied: %1").replace("%1", juce::String(describeSetup(best->setup))),
                      juce::dontSendNotification);
    }
  };
  addAndMakeVisible(apply_);
  copy_.setButtonText(TRANS("Copy report"));
  copy_.setEnabled(false);
  copy_.onClick = [this] {
    if (check_ != nullptr) juce::SystemClipboard::copyTextToClipboard(perfCheckReport(proc_, *check_));
  };
  addAndMakeVisible(copy_);
  table_.setMultiLine(true);
  table_.setReadOnly(true);
  table_.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)));
  table_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff1d2027));
  table_.setColour(juce::TextEditor::textColourId, kText);
  addAndMakeVisible(table_);
  setSize(560, 440);
}

PerformanceCheckPanel::~PerformanceCheckPanel() {
  stopTimer();
  // The player's settings back before the window goes.
  check_.reset();
}

void PerformanceCheckPanel::startCheck() {
  if (checking()) return;
  if (proc_.organLoading() || proc_.organModel().keyboards.empty()) {
    status_.setText(TRANS("Load an organ first."), juce::dontSendNotification);
    return;
  }
  check_ = std::make_unique<PerformanceCheck>(rig_);
  loadsAtStart_ = proc_.organLoads();
  check_->start(nowMs(), ProcessorPerfRig::available());
  if (rig_.keyCount() == 0) {
    check_->cancel();
    status_.setText(TRANS("This organ has no keys to play."), juce::dontSendNotification);
    return;
  }
  start_.setButtonText(TRANS("Stop"));
  apply_.setEnabled(false);
  copy_.setEnabled(false);
  table_.clear();
  startTimer(20);
}

void PerformanceCheckPanel::stopCheck() {
  if (check_ != nullptr) check_->cancel();
  showResult();
}

void PerformanceCheckPanel::timerCallback() {
  if (check_ == nullptr) return;
  // A load under the check: the organ it played is gone.
  if (check_->running() && (proc_.organLoading() || proc_.organLoads() != loadsAtStart_)) {
    rig_.organChanged();
    check_->cancel();
  }
  if (check_->tick(nowMs())) {
    status_.setText(TRANS("Measuring %1 of %2: a chord of %3 keys, %4 voices")
                        .replace("%1", juce::String(check_->runIndex() + 1))
                        .replace("%2", juce::String(check_->runCount()))
                        .replace("%3", juce::String(check_->chordNow()))
                        .replace("%4", juce::String(proc_.soundingVoices())),
                    juce::dontSendNotification);
    return;
  }
  showResult();
}

void PerformanceCheckPanel::showResult() {
  stopTimer();
  start_.setButtonText(TRANS("Start"));
  if (check_ == nullptr) return;
  table_.setText(perfCheckReport(proc_, *check_), false);
  const auto* best = check_->best();
  const bool other = best != nullptr && best->setup != check_->playerSetup();
  apply_.setEnabled(other && !check_->cancelled());
  copy_.setEnabled(!check_->runs().empty());
  if (best != nullptr && !check_->cancelled())
    proc_.setLastPerformanceCheck(optionLabel(*best, check_->playerSetup()) + ", " + juce::String(best->voices) +
                                  " voices (" + juce::String(describeSetup(best->setup)) + ")");
  status_.setText(check_->cancelled() ? TRANS("Stopped. Your settings are back.")
                  : other             ? TRANS("Done. Your settings are back; the best can be applied.")
                                      : TRANS("Done. Your settings are the best measured."),
                  juce::dontSendNotification);
}

void PerformanceCheckPanel::paint(juce::Graphics& g) { g.fillAll(kBackground); }

void PerformanceCheckPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  intro_.setBounds(r.removeFromTop(70));
  r.removeFromTop(6);
  auto row = r.removeFromTop(28);
  start_.setBounds(row.removeFromLeft(100));
  row.removeFromLeft(8);
  apply_.setBounds(row.removeFromLeft(190));
  row.removeFromLeft(8);
  copy_.setBounds(row.removeFromLeft(120));
  r.removeFromTop(6);
  status_.setBounds(r.removeFromTop(24));
  r.removeFromTop(6);
  table_.setBounds(r);
}

PerformanceCheckWindow::PerformanceCheckWindow(MasterpieceProcessor& p)
    : juce::DocumentWindow(TRANS("Performance check"), kBackground, juce::DocumentWindow::closeButton) {
  setUsingNativeTitleBar(true);
  setContentOwned(new PerformanceCheckPanel(p), true);
  setResizable(true, false);
  fitToScreen(*this);
}

void PerformanceCheckWindow::closeButtonPressed() {
  // Closed while it plays: stopped, the player's settings back.
  if (auto* panel = dynamic_cast<PerformanceCheckPanel*>(getContentComponent()))
    if (panel->checking()) panel->stopCheck();
  showFloating(*this, false, false);
}

}  // namespace mp::ui
