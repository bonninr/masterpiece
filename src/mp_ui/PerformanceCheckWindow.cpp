// SPDX-License-Identifier: GPL-3.0-only
#include "PerformanceCheckWindow.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <thread>

#include "../mp_core/TestSound.h"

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

std::vector<PerformanceCheck::Option> ProcessorPerfRig::available(bool firstStart) {
  using O = PerformanceCheck::Option;
  // The order of the gains measured on each system (#1422): real-time
  // threads first everywhere; quick sleep next on a Mac, where it gives far
  // more voices on some machines, and last elsewhere, where it mostly loses.
 #if JUCE_MAC || JUCE_IOS
  const O order[] = {O::Realtime, O::QuickSleep, O::Chunks32, O::FixedShares, O::Prefetch,
                     O::Faster, O::EveryProcessor, O::BypassEffects};
 #elif JUCE_WINDOWS
  // Fixed shares won 11 of the 20 Windows and Linux cells, most of them on
  // Windows; prefetch 4/4 gave Windows up to 7%.
  const O order[] = {O::Realtime, O::FixedShares, O::Prefetch, O::Chunks32,
                     O::Faster, O::EveryProcessor, O::QuickSleep, O::BypassEffects};
 #else
  const O order[] = {O::Realtime, O::Chunks32, O::FixedShares, O::Prefetch,
                     O::Faster, O::EveryProcessor, O::QuickSleep, O::BypassEffects};
 #endif
  const bool many = MasterpieceProcessor::usableProcessors() > 1;
  std::vector<O> out;
  for (const O o : order) {
    if (o == O::Faster && simd::detect() == simd::Isa::None) continue;
    if (o == O::Realtime && !MasterpieceProcessor::realtimeThreadsSupported()) continue;
    if ((o == O::EveryProcessor || o == O::QuickSleep || o == O::FixedShares || o == O::Chunks32) && !many)
      continue;
    // Bypassing the effects changes the sound: the player's choice alone.
    if (o == O::BypassEffects && firstStart) continue;
    out.push_back(o);
  }
  return out;
}

PerfSetup ProcessorPerfRig::save() {
  setup_.faster = proc_.fasterEngine();
  setup_.realtime = proc_.realtimeThreads();
  setup_.everyProcessor = proc_.everyProcessor();
  setup_.quickSleep = proc_.quickSleep();
  setup_.sharing = proc_.renderSharing();
  setup_.prefetch = proc_.prefetchVoices();
  engine_ = proc_.engineSwitch();
  setup_.bypassEffects = engine_.simpleWavOnly;
  autoVoices_ = proc_.autoVoiceLimit();
  stops_.clear();
  switches_.clear();
  {
    // Read between two blocks: the audio thread rewrites these sets when a
    // stop arrives over MIDI.
    const juce::ScopedLock lock(proc_.getCallbackLock());
    std::map<Id, std::vector<Id>> byDivision;
    for (const auto& e : proc_.stopList()) {
      stops_.emplace_back(e.stopId, proc_.stopEngaged(e.stopId));
      if (e.playable && !e.control) byDivision[e.divisionId].push_back(e.stopId);
    }
    order_.clear();
    for (size_t i = 0;; ++i) {
      bool any = false;
      for (const auto& [div, ids] : byDivision)
        if (i < ids.size()) {
          order_.push_back(ids[i]);
          any = true;
        }
      if (!any) break;
    }
    for (const auto& section : panelSections(proc_))
      for (const auto& el : section.elements)
        if (el.coupler && el.kind == PanelElement::Kind::Switch)
          switches_.emplace_back(el.id, proc_.switchEngaged(el.id));
  }
  // Every switch the organ's Tutti draws as well (#1533): an intermanual
  // coupler can be the pedal's only way to a division, and a ventil the wind
  // of a division's reeds. Unison offs, bass and melody couplers and
  // tremulants stay as the player left them.
  {
    const auto& elements = proc_.playerCombinations().elements();
    std::set<Id> leave, seen;
    for (const auto& e : elements)
      if (e.kind == PlayerCombinations::ElementKind::Switch && (e.unisonOff || e.bassOrMelody)) leave.insert(e.id);
    switches_.erase(std::remove_if(switches_.begin(), switches_.end(),
                                   [&](const auto& s) { return leave.count(s.first) != 0; }),
                    switches_.end());
    for (const auto& s : switches_) seen.insert(s.first);
    const auto suggestions = proc_.readyMadeSuggestions();
    if (!suggestions.empty() && suggestions.back().name == "Tutti") {
      const auto& drawn = suggestions.back().drawn;
      for (size_t i = 0; i < elements.size() && i < drawn.size(); ++i)
        if (elements[i].kind == PlayerCombinations::ElementKind::Switch && drawn[i] && seen.insert(elements[i].id).second)
          switches_.emplace_back(elements[i].id, proc_.switchEngaged(elements[i].id));
    }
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
  // The computer's limit is what is measured, not the player's.
  proc_.liftPolyphonyForCheck(true);
  for (const auto& [id, on] : stops_)
    if (!on) proc_.setStopEngaged(id, true);
  for (const auto& [id, on] : switches_)
    if (!on) proc_.setSwitchEngaged(id, true);
}

void ProcessorPerfRig::drawStops(int n) {
  n = std::clamp(n, 0, stopCount());
  for (int i = 0; i < stopCount(); ++i) {
    const Id id = order_[static_cast<size_t>(i)];
    if (proc_.stopEngaged(id) != (i < n)) proc_.setStopEngaged(id, i < n);
  }
}

void ProcessorPerfRig::apply(const PerfSetup& s) {
  if (proc_.fasterEngine() != s.faster) proc_.setFasterEngine(s.faster);
  if (proc_.realtimeThreads() != s.realtime && MasterpieceProcessor::realtimeThreadsSupported())
    proc_.setRealtimeThreads(s.realtime);
  if (proc_.everyProcessor() != s.everyProcessor) proc_.setEveryProcessor(s.everyProcessor);
  if (proc_.quickSleep() != s.quickSleep) proc_.setQuickSleep(s.quickSleep);
  if (proc_.renderSharing() != s.sharing) proc_.setRenderSharing(s.sharing);
  if (proc_.prefetchVoices() != s.prefetch) proc_.setPrefetchVoices(s.prefetch);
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
  proc_.liftPolyphonyForCheck(false);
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
#else
  const double t = processorTemperatureC();
  if (t < 0.0) return {};
  return (juce::String(juce::roundToInt(t)) + juce::String::fromUTF8(" \xc2\xb0" "C")).toStdString();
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
  if (p.renderSharing() != s.sharing) p.setRenderSharing(s.sharing);
  if (p.prefetchVoices() != s.prefetch) p.setPrefetchVoices(s.prefetch);
  auto sw = p.engineSwitch();
  if (sw.simpleWavOnly != s.bypassEffects) {
    sw.simpleWavOnly = s.bypassEffects;
    p.setEngineSwitch(sw);
    // The bypass is the organ's setting, kept with it.
    p.saveSettings();
  }
}

int applyPerfVoices(MasterpieceProcessor& p, const PerformanceCheck::Run& best) {
  if (best.voices <= 0) return 0;
  const int now = p.voicePool();
  const int voices = best.late ? best.voices : std::max(now, best.voices);
  if (voices == now) return 0;
  p.setPolyphonyLimit(voices);
  return voices;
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
    case O::FixedShares: return juce::String(player.sharing == 1 ? "Chunks of 16" : "Fixed shares");
    case O::Chunks32: return juce::String(player.sharing == 2 ? "Chunks of 16" : "Chunks of 32");
    case O::Prefetch: return juce::String("Prefetch") + " " + onOff(player.prefetch == 0);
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
      << padLeft(juce::String("Stops"), 7)
      << padLeft(juce::String("Speed"), 7) << (heat ? padLeft(juce::String("Heat"), 10) : juce::String()) << "  "
      << juce::String("Ended by") << "\n";
  for (const auto& r : c.runs()) {
    const juce::String speed = first > 0.0 && r.speed > 0.0
                                   ? juce::String(juce::roundToInt(100.0 * r.speed / first)) + "%"
                                   : juce::String("-");
    out << padRight(optionLabel(r, player), width) << padLeft(juce::String(r.voices), 8)
        << padLeft(juce::String(r.keys), 6)
        << padLeft(r.stops > 0 ? juce::String(r.stops) : juce::String("all"), 7) << padLeft(speed, 7)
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
      juce::String applied = juce::String(describeSetup(best->setup));
      if (const int voices = applyPerfVoices(proc_, *best); voices > 0)
        applied << ", " << TRANS("polyphony %1").replace("%1", juce::String(voices));
      status_.setText(TRANS("Applied: %1").replace("%1", applied), juce::dontSendNotification);
      apply_.setEnabled(false);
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
  // Other settings, or another polyphony limit, to apply.
  const bool other = best != nullptr && (best->setup != check_->playerSetup() ||
                                         (best->late ? best->voices : std::max(proc_.voicePool(), best->voices)) !=
                                             proc_.voicePool());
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

// ---- The first-start check on the bench organ ----

namespace {

// Writes the bench organ and loads it into the bench engine, off the message
// thread.
class BenchPreparer final : public juce::Thread {
public:
  BenchPreparer(MasterpieceProcessor& bench, juce::File folder, int rate, std::atomic<bool>& cancelled,
                std::function<void(juce::File, juce::String)> done)
      : juce::Thread("performance bench"), bench_(bench), folder_(std::move(folder)), rate_(rate),
        cancelled_(cancelled), done_(std::move(done)) {}
  void run() override {
    BenchOrganOptions o;
    o.sampleRate = rate_;
    const auto made = writeBenchOrgan(folder_.getFullPathName().toStdString(), o,
                                      [this](double) { return !cancelled_.load() && !threadShouldExit(); });
    juce::File organ;
    juce::String error;
    if (!made.ok) {
      error = made.error;
    } else if (!cancelled_.load()) {
      organ = juce::File(juce::String(made.organFile.string()));
      const auto loaded = bench_.loadOrgan(organ);
      if (!loaded.ok) error = juce::String(loaded.error);
    }
    done_(organ, error);
  }

private:
  MasterpieceProcessor& bench_;
  juce::File folder_;
  int rate_;
  std::atomic<bool>& cancelled_;
  std::function<void(juce::File, juce::String)> done_;
};

// Renders the bench engine a block at a time at the device's pace, into a
// buffer nobody hears: the engine times each block against the audio it
// makes, as on the device.
class BenchPacer final : public juce::Thread {
public:
  BenchPacer(MasterpieceProcessor& bench, double rate, int block)
      : juce::Thread("performance bench audio"), bench_(bench), rate_(rate), block_(block) {}
  void run() override {
    using clock = std::chrono::steady_clock;
    juce::AudioBuffer<float> buf(2, block_);
    juce::MidiBuffer none;
    const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(block_ / rate_));
    auto next = clock::now();
    while (!threadShouldExit()) {
      buf.clear();
      {
        // The lock the engine takes to start its render threads again when a
        // setting changes: without it a render ran on workers being replaced.
        const juce::ScopedLock lock(bench_.getCallbackLock());
        bench_.processBlock(buf, none);
      }
      next += period;
      const auto now = clock::now();
      if (now >= next) {
        next = now;  // late: the next block starts at once, as a device asks
        continue;
      }
      // Sleep most of the wait, then yield to the deadline: a plain sleep
      // overshoots by a millisecond or more on some systems.
      if (next - now > std::chrono::milliseconds(2)) std::this_thread::sleep_until(next - std::chrono::milliseconds(2));
      while (clock::now() < next && !threadShouldExit()) std::this_thread::yield();
    }
  }

private:
  MasterpieceProcessor& bench_;
  double rate_;
  int block_;
};

juce::AudioDeviceManager* g_devices = nullptr;

// One folder per process: the program and a plugin, or two test runs, that
// check at once would otherwise write and delete the same files while the
// other one reads them, and a sample file cut short under a reader crashes it.
juce::File benchFolder() {
  static const juce::String id = juce::String::toHexString(juce::Random::getSystemRandom().nextInt64());
  return juce::File::getSpecialLocation(juce::File::tempDirectory)
      .getChildFile("Masterpiece performance bench " + id);
}

// Bench folders a closed or crashed process left behind, a day old or more.
void removeStaleBenchFolders() {
  const auto temp = juce::File::getSpecialLocation(juce::File::tempDirectory);
  const auto dayAgo = juce::Time::getCurrentTime() - juce::RelativeTime::days(1);
  for (const auto& f : temp.findChildFiles(juce::File::findDirectories, false, "Masterpiece performance bench*"))
    if (f != benchFolder() && f.getLastModificationTime() < dayAgo) f.deleteRecursively();
}

}  // namespace

void setAudioDevices(juce::AudioDeviceManager* devices) { g_devices = devices; }
juce::AudioDeviceManager* audioDevices() { return g_devices; }

// The driver and buffer search. Each candidate, a driver at a buffer size,
// plays the bench organ through the real device for a few seconds with the
// output kept silent; a block that renders past its time, a callback that
// comes late, or an underrun the driver counts makes it fail. Per driver the
// buffer grows from the smallest until one passes; the passing candidate with
// the least latency wins, and with none the device returns as it was.
class BenchAudioSearch final : public juce::AudioIODeviceCallback {
public:
  BenchAudioSearch(juce::AudioDeviceManager& devices, MasterpieceProcessor& bench, std::function<void()> rehold)
      : devices_(devices), bench_(bench), rehold_(std::move(rehold)) {
    originalType_ = devices_.getCurrentAudioDeviceType();
    original_ = devices_.getAudioDeviceSetup();
    rate_ = bench_.getSampleRate();
    for (const auto& name : preferredTypes())
      for (auto* t : devices_.getAvailableDeviceTypes())
        if (t->getTypeName() == name) {
          t->scanForDevices();
          const auto outs = t->getDeviceNames(false);
          if (outs.isEmpty()) continue;
          const auto device = deviceFor(name, outs, t->getDefaultDeviceIndex(false));
          if (device.isNotEmpty()) types_.push_back({name, device});
        }
    // None of those here: the driver in use, at its device.
    if (types_.empty() && originalType_.isNotEmpty() && original_.outputDeviceName.isNotEmpty())
      types_.push_back({originalType_, original_.outputDeviceName});
    devices_.addAudioCallback(this);
  }
  ~BenchAudioSearch() override { devices_.removeAudioCallback(this); }

  // Drivers in the order to try, best first, of those this system has.
  // Exclusive mode stays out: it silences every other program.
  static juce::StringArray preferredTypes() {
#if JUCE_WINDOWS
    return {"ASIO", "Windows Audio (Low Latency Mode)", "Windows Audio"};
#elif JUCE_LINUX || JUCE_BSD
    return {"JACK", "ALSA"};
#else
    juce::StringArray a;
    if (g_devices != nullptr) a.add(g_devices->getCurrentAudioDeviceType());
    return a;
#endif
  }
  // A driver of the same output only: the player's speakers or interface,
  // never another device, a generic ASIO wrapper, a virtual mixer or a
  // Bluetooth output. Empty when this driver type has none.
  juce::String deviceFor(const juce::String& type, const juce::StringArray& outs, int defaultIndex) const {
    const auto& was = original_.outputDeviceName;
    if (type == originalType_ && was.isNotEmpty()) return outs.contains(was) ? was : juce::String();
    if (was.isEmpty()) {
      const auto d = outs[juce::jlimit(0, outs.size() - 1, defaultIndex)];
      return skipped(d) ? juce::String() : d;
    }
    for (const auto& o : outs)
      if (!skipped(o) && sameHardware(o, was)) return o;
    return {};
  }
  static bool skipped(const juce::String& name) {
    const auto n = name.toLowerCase();
    for (const char* w : {"asio4all", "flexasio", "asio2wasapi", "generic low latency", "voicemeeter", "vb-audio",
                          "virtual", "bluetooth", "hands-free", "handsfree", "airpods"})
      if (n.contains(w)) return true;
    return false;
  }
  // Two names of one device: "Speakers (Studio 2c)" and "Studio 2c ASIO"
  // share a word of four letters or more that is not a generic one.
  static bool sameHardware(const juce::String& a, const juce::String& b) {
    if (a == b) return true;
    auto words = [](const juce::String& s) {
      juce::StringArray w;
      w.addTokens(s.toLowerCase().replaceCharacters("()[]-_,.", "        "), " ", "");
      w.removeEmptyStrings();
      juce::StringArray kept;
      for (const auto& x : w)
        if (x.length() >= 4 && !juce::StringArray{"audio", "speakers", "speaker", "output", "outputs", "device",
                                                  "driver", "asio", "headphones", "digital", "analog", "stereo",
                                                  "line", "realtek", "high", "definition"}
                                    .contains(x))
          kept.add(x);
      return kept;
    };
    const auto wa = words(a), wb = words(b);
    for (const auto& x : wa)
      if (wb.contains(x)) return true;
    return false;
  }
  static std::vector<int> bufferSteps() { return {64, 96, 128, 192, 256, 384, 512, 1024}; }
  int candidatesPlanned() const { return static_cast<int>(types_.size()) * 3; }

  // One step on the message thread; false once it is done.
  bool step(int64_t now) {
    if (done_) return false;
    if (state_ == State::Next) {
      if (!(confirming_ ? confirmNext() : applyNext())) {
        if (!confirming_ && best_.buffer != 0) {
          // The scan is over: one size above the smallest clean one, for the
          // load of real playing, confirmed for a longer stretch.
          confirming_ = true;
          lowest_ = best_;
          const auto steps = bufferSteps();
          const int at = static_cast<int>(std::find(steps.begin(), steps.end(), best_.buffer) - steps.begin());
          // Every larger size, smallest first: one that stutters under the
          // longer run hands over to the next one up.
          for (int i = at + 1; i < static_cast<int>(steps.size()); ++i)
            confirmList_.push_back(steps[static_cast<size_t>(i)]);
          confirmOpened_ = false;
          if (confirmNext()) {
            state_ = State::Settle;
            stateMs_ = now;
            return true;
          }
        }
        if (confirming_) best_ = confirmed_;
        finish();
        return false;
      }
      state_ = State::Settle;
      stateMs_ = now;
      return true;
    }
    if (state_ == State::Settle && now - stateMs_ >= kSettleMs) {
      rehold_();
      measuring_ = false;
      late_ = 0;
      lastTick_ = 0;
      xruns0_ = xruns();
      measuring_ = true;
      state_ = State::Measure;
      stateMs_ = now;
      return true;
    }
    if (state_ == State::Measure && now - stateMs_ >= (confirming_ ? kConfirmMs : kMeasureMs)) {
      measuring_ = false;
      const int x = xruns() >= 0 && xruns0_ >= 0 ? xruns() - xruns0_ : 0;
      const bool clean = late_.load() == 0 && x == 0 && blocks_.load() > 0;
      ++tried_;
      juce::Logger::writeToLog("automatic setup: " + current_.type + ", " + juce::String(current_.buffer) +
                               " samples: " + (clean ? "clean" : juce::String(late_.load()) + " late, " +
                                                                      juce::String(x) + " underruns"));
      if (confirming_) {
        if (clean) {
          confirmed_ = current_;
          confirmList_.clear();
        }
      } else if (clean) {
        if (best_.buffer == 0 || latency(current_) < latency(best_)) best_ = current_;
        ++typeIndex_;
        stepIndex_ = 0;
      } else {
        ++stepIndex_;
      }
      state_ = State::Next;
    }
    return true;
  }
  // Stopped early: the best so far kept.
  void stop() {
    if (!done_) finish();
  }
  int tried() const { return tried_; }
  bool confirming() const { return confirming_; }
  int confirmSeconds() const { return static_cast<int>(kConfirmMs / 1000); }
  juce::String current() const { return current_.type + ", " + juce::String(current_.buffer); }
  // "ASIO, 128 samples (2.7 ms)", empty when nothing passed.
  juce::String result() const {
    if (best_.buffer == 0) return {};
    auto s = best_.type + ", " + juce::String(best_.buffer) + " samples (" +
             juce::String(1000.0 * best_.buffer / rate_, 1) + " ms)";
    if (lowest_.buffer != 0 && lowest_.buffer < best_.buffer)
      s << "; " << juce::String(lowest_.buffer) << " samples play clean in a short test";
    return s;
  }

  void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* outputs, int numOutputs,
                                        int numSamples, const juce::AudioIODeviceCallbackContext&) override {
    const auto start = juce::Time::getHighResolutionTicks();
    const double period = numSamples / rate_;
    if (measuring_.load() && lastTick_ != 0) {
      const double gap = juce::Time::highResolutionTicksToSeconds(start - lastTick_);
      if (gap > 1.6 * period) late_.fetch_add(1);
    }
    lastTick_ = start;
    if (numSamples <= buffer_.getNumSamples()) {
      juce::AudioBuffer<float> view(buffer_.getArrayOfWritePointers(), 2, numSamples);
      view.clear();
      juce::MidiBuffer none;
      const juce::ScopedLock lock(bench_.getCallbackLock());
      bench_.processBlock(view, none);
    }
    // Silent: the organ is measured, never heard.
    for (int c = 0; c < numOutputs; ++c)
      if (outputs[c] != nullptr) juce::FloatVectorOperations::clear(outputs[c], numSamples);
    if (measuring_.load()) {
      blocks_.fetch_add(1);
      if (juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - start) > period)
        late_.fetch_add(1);
    }
  }
  void audioDeviceAboutToStart(juce::AudioIODevice* device) override {
    const int block = device->getCurrentBufferSizeSamples();
    buffer_.setSize(2, std::max(block, 4096));
    bench_.setRateAndBufferSizeDetails(device->getCurrentSampleRate(), block);
    bench_.prepareToPlay(device->getCurrentSampleRate(), block);
    lastTick_ = 0;
  }
  void audioDeviceStopped() override {}

private:
  struct Type {
    juce::String type, device;
  };
  struct Candidate {
    juce::String type;
    int buffer = 0;
  };
  enum class State { Next, Settle, Measure };
  // Stutters come every few seconds on some systems: the chosen size plays
  // kConfirmMs before it is kept.
  static constexpr int64_t kSettleMs = 800, kMeasureMs = 2500, kConfirmMs = 20000;
  double latency(const Candidate& c) const { return c.buffer / rate_; }
  int xruns() const {
    auto* d = devices_.getCurrentAudioDevice();
    return d != nullptr ? d->getXRunCount() : -1;
  }
  // The next candidate opened; false when none is left.
  bool applyNext() {
    const auto steps = bufferSteps();
    while (typeIndex_ < static_cast<int>(types_.size())) {
      const auto& t = types_[static_cast<size_t>(typeIndex_)];
      // A larger buffer than the best found elsewhere cannot win.
      while (stepIndex_ < static_cast<int>(steps.size()) &&
             (best_.buffer != 0 && steps[static_cast<size_t>(stepIndex_)] >= best_.buffer))
        stepIndex_ = static_cast<int>(steps.size());
      if (stepIndex_ >= static_cast<int>(steps.size())) {
        ++typeIndex_;
        stepIndex_ = 0;
        continue;
      }
      const int wanted = steps[static_cast<size_t>(stepIndex_)];
      if (open(t, wanted)) {
        current_ = {t.type, wanted};
        return true;
      }
      ++stepIndex_;
    }
    return false;
  }
  bool open(const Type& t, int buffer) {
    if (devices_.getCurrentAudioDeviceType() != t.type) devices_.setCurrentAudioDeviceType(t.type, true);
    auto setup = devices_.getAudioDeviceSetup();
    setup.outputDeviceName = t.device;
    setup.inputDeviceName = {};
    setup.sampleRate = rate_;
    setup.bufferSize = buffer;
    const auto error = devices_.setAudioDeviceSetup(setup, true);
    auto* d = devices_.getCurrentAudioDevice();
    return error.isEmpty() && d != nullptr && d->getCurrentBufferSizeSamples() == buffer &&
           std::abs(d->getCurrentSampleRate() - rate_) < 1.0;
  }
  // The next size to confirm, opened; false when none is left.
  bool confirmNext() {
    while (!confirmList_.empty()) {
      const int b = confirmList_.front();
      confirmList_.erase(confirmList_.begin());
      for (const auto& t : types_)
        if (t.type == lowest_.type && open(t, b)) {
          current_ = {t.type, b};
          confirmOpened_ = true;
          return true;
        }
    }
    // No larger size opens on this driver: the smallest clean one, confirmed.
    if (!confirmOpened_ && !confirmedLowest_) {
      confirmedLowest_ = true;
      for (const auto& t : types_)
        if (t.type == lowest_.type && open(t, lowest_.buffer)) {
          current_ = lowest_;
          return true;
        }
    }
    return false;
  }
  void finish() {
    done_ = true;
    measuring_ = false;
    devices_.removeAudioCallback(this);
    bool kept = false;
    if (best_.buffer != 0)
      for (const auto& t : types_)
        if (t.type == best_.type) kept = open(t, best_.buffer);
    if (!kept) {
      // Nothing passed, or the winner no longer opens: the device as it was.
      if (devices_.getCurrentAudioDeviceType() != originalType_)
        devices_.setCurrentAudioDeviceType(originalType_, true);
      devices_.setAudioDeviceSetup(original_, true);
      best_ = {};
    }
  }

  juce::AudioDeviceManager& devices_;
  MasterpieceProcessor& bench_;
  std::function<void()> rehold_;
  juce::String originalType_;
  juce::AudioDeviceManager::AudioDeviceSetup original_;
  double rate_ = 48000.0;
  std::vector<Type> types_;
  int typeIndex_ = 0, stepIndex_ = 0, tried_ = 0;
  Candidate current_, best_, lowest_, confirmed_;
  bool confirming_ = false;
  std::vector<int> confirmList_;
  bool confirmOpened_ = false, confirmedLowest_ = false;
  State state_ = State::Next;
  int64_t stateMs_ = 0;
  bool done_ = false;
  juce::AudioBuffer<float> buffer_{2, 4096};
  std::atomic<bool> measuring_{false};
  std::atomic<int> late_{0}, blocks_{0};
  juce::int64 lastTick_ = 0;
  int xruns0_ = -1;
};

BenchCheck::BenchCheck(MasterpieceProcessor& player) : player_(player) {}

BenchCheck::~BenchCheck() {
  alive_->store(false);
  stopTimer();
  cancelled_ = true;
  if (preparer_ != nullptr) preparer_->stopThread(-1);
  if (check_ != nullptr && check_->running()) check_->cancel();
  if (pacer_ != nullptr) pacer_->stopThread(2000);
  if (search_ != nullptr) search_->stop();
  search_.reset();
  if (bench_ != nullptr) bench_->releaseResources();
}

void BenchCheck::start() {
  if (running()) return;
  phase_ = Phase::Preparing;
  cancelled_ = false;
  const double rate = player_.getSampleRate() > 0.0 ? player_.getSampleRate() : 48000.0;
  const int block = player_.getBlockSize() > 0 ? player_.getBlockSize() : 256;
  previous_ = {player_.fasterEngine(), player_.realtimeThreads(), player_.everyProcessor(),
               player_.engineSwitch().simpleWavOnly, player_.quickSleep(), player_.renderSharing(),
               player_.prefetchVoices()};
  previousPolyphony_ = player_.polyphonyLimit();
  if (g_devices != nullptr) {
    previousType_ = g_devices->getCurrentAudioDeviceType();
    previousAudio_ = g_devices->getAudioDeviceSetup();
  }
  changed_ = false;
  bench_ = std::make_unique<MasterpieceProcessor>();
  // The rate and block the pacer renders at: a device sets them on the
  // player, and nothing does on this engine. Read back as 0, the pacer
  // rendered empty blocks and the bench organ never sounded.
  bench_->setRateAndBufferSizeDetails(rate, block);
  bench_->prepareToPlay(rate, block);
  say(TRANS("Preparing the automatic setup..."));
  // How busy the processor is with other programs: half a second before the
  // bench organ is written, which keeps the processor busy itself.
  busyPercent_ = -1;
  hottest_ = -1.0;
  macHot_ = false;
  busy_.begin();
  auto alive = alive_;
  juce::Timer::callAfterDelay(600, [this, alive] {
    if (!alive->load() || phase_ != Phase::Preparing) return;
    busyPercent_ = busy_.percent();
    sampleConditions();
    if (cancelled_.load()) finish();
    else launch();
  });
}

void BenchCheck::sampleConditions() {
  hottest_ = std::max(hottest_, processorTemperatureC());
  const auto mac = macThermalState();
  macHot_ = macHot_ || mac == "serious" || mac == "critical";
  // The rule is conditionsWarning's; the words here, to translate.
  juce::StringArray warning;
  if (busyPercent_ >= kBusyWarnPercent)
    warning.add(TRANS("Other programs use %1% of the processor: close web browsers and other heavy programs, "
                      "then check again.")
                    .replace("%1", juce::String(busyPercent_)));
  if (hottest_ >= kHotWarnC)
    warning.add(TRANS("The processor is at %1: a hot processor slows down, and the numbers can read low.")
                    .replace("%1", juce::String(juce::roundToInt(hottest_)) + juce::String::fromUTF8(" \xc2\xb0" "C")));
  else if (macHot_)
    warning.add(TRANS("The processor runs hot: a hot processor slows down, and the numbers can read low."));
  if (onBatteryOrSaving() == 1)
    warning.add(TRANS("This computer runs on battery or saves power: plug it in and check again, as the "
                      "numbers change on mains power."));
  if (onConditions) {
    if (!warning.isEmpty())
      onConditions(warning.joinIntoString(" "), true);
    else
      onConditions(TRANS("Close web browsers and other heavy programs first. The results hold for a computer "
                         "as busy and as warm as now: %1.")
                       .replace("%1", juce::String(describeConditions(busyPercent_, hottest_))),
                   false);
  }
}

void BenchCheck::launch() {
  auto alive = alive_;
  const double rate = bench_->getSampleRate();
  removeStaleBenchFolders();
  preparer_ = std::make_unique<BenchPreparer>(*bench_, benchFolder(), static_cast<int>(rate), cancelled_,
                                              [this, alive](juce::File organ, juce::String error) {
                                                juce::MessageManager::callAsync([this, alive, organ, error] {
                                                  if (alive->load()) prepared(organ, error);
                                                });
                                              });
  preparer_->startThread(juce::Thread::Priority::low);
}

void BenchCheck::prepared(const juce::File& organ, const juce::String& error) {
  if (preparer_ != nullptr) preparer_->stopThread(-1);
  if (cancelled_.load() || organ == juce::File() || error.isNotEmpty()) {
    if (error.isNotEmpty() && error != "cancelled")
      juce::Logger::writeToLog("performance check: the bench organ failed: " + error);
    finish();
    return;
  }
  // Past any voice limit: the check measures the computer.
  bench_->setPolyphonyLimit(MasterpieceProcessor::maxPolyphonySetting());
  pacer_ = std::make_unique<BenchPacer>(*bench_, bench_->getSampleRate(), bench_->getBlockSize());
  pacer_->startThread(juce::Thread::Priority::highest);
  rig_ = std::make_unique<ProcessorPerfRig>(*bench_);
  check_ = std::make_unique<PerformanceCheck>(*rig_);
  measureStartMs_ = runStartMs_ = nowMs();
  runMs_.clear();
  check_->start(measureStartMs_, ProcessorPerfRig::available(true));
  phase_ = Phase::Measuring;
  startTimer(20);
}

void BenchCheck::estimate(int64_t now) {
  while (static_cast<int>(runMs_.size()) < check_->runIndex()) {
    runMs_.push_back(now - runStartMs_);
    runStartMs_ = now;
  }
  const int after = std::max(0, check_->runCount() - check_->runIndex() - 1);
  const int64_t left = PerformanceCheck::estimateLeftMs(runMs_, now - runStartMs_, after);
  const int64_t done = now - measureStartMs_;
  progress_ = static_cast<double>(done) / static_cast<double>(done + left);
  secondsLeft_ = static_cast<int>((left + 999) / 1000);
}

void BenchCheck::timerCallback() {
  if (check_ == nullptr) return;
  if (nowMs() - lastHeatMs_ >= 2000) {
    lastHeatMs_ = nowMs();
    sampleConditions();
  }
  if (phase_ == Phase::Audio) {
    if (search_ != nullptr && search_->step(nowMs())) {
      const int planned = std::max(1, search_->candidatesPlanned());
      progress_ = juce::jlimit(0.0, 0.99, 0.8 + 0.2 * search_->tried() / planned);
      secondsLeft_ = search_->confirming() ? search_->confirmSeconds()
                                           : std::max(1, (planned - search_->tried()) * 3300 / 1000 + 21);
      if (search_->confirming())
        say(TRANS("Confirming the audio driver for %1 seconds: %2 samples")
                .replace("%1", juce::String(search_->confirmSeconds()))
                .replace("%2", search_->current()));
      else
        say(TRANS("Testing the audio driver: %1 samples").replace("%1", search_->current()));
      return;
    }
    finish();
    return;
  }
  if (check_->tick(nowMs())) {
    estimate(nowMs());
    say(TRANS("Measuring %1 of %2: %3 voices")
            .replace("%1", juce::String(check_->runIndex() + 1))
            .replace("%2", juce::String(check_->runCount()))
            .replace("%3", juce::String(bench_->soundingVoices())));
    return;
  }
  if (!cancelled_.load() && g_devices != nullptr && g_devices->getCurrentAudioDevice() != nullptr) startAudio();
  else finish();
}

void BenchCheck::startAudio() {
  // The best engine settings on the bench, and half the voices they gave:
  // the load the device must carry with no late block.
  const auto* best = check_->best();
  if (best == nullptr || best->voices <= 0 || best->keys <= 0) {
    finish();
    return;
  }
  if (pacer_ != nullptr) pacer_->stopThread(2000);
  pacer_.reset();
  rig_->apply(best->setup);
  const int keys = std::max(1, best->keys / 2);
  auto* rig = rig_.get();
  search_ = std::make_unique<BenchAudioSearch>(*g_devices, *bench_, [rig, keys] {
    rig->hold(0);
    rig->hold(keys);
  });
  phase_ = Phase::Audio;
}

void BenchCheck::restorePrevious() {
  if (running() || !changed_) return;
  applyPerfSetup(player_, previous_);
  player_.setPolyphonyLimit(previousPolyphony_);
  if (g_devices != nullptr && previousType_.isNotEmpty()) {
    if (g_devices->getCurrentAudioDeviceType() != previousType_)
      g_devices->setCurrentAudioDeviceType(previousType_, true);
    g_devices->setAudioDeviceSetup(previousAudio_, true);
  }
  changed_ = false;
  say(TRANS("Your previous settings are back."));
}

void BenchCheck::stop() {
  if (!running()) return;
  cancelled_ = true;
  if (check_ != nullptr && check_->running()) check_->cancel();
  if (phase_ == Phase::Measuring || phase_ == Phase::Audio) finish();
  // Preparing: prepared() finishes once the work stops.
}

void BenchCheck::finish() {
  stopTimer();
  if (pacer_ != nullptr) pacer_->stopThread(2000);
  juce::String audio;
  if (search_ != nullptr) {
    search_->stop();
    audio = search_->result();
    search_.reset();
  }
  juce::String status = TRANS("Performance check stopped.");
  if (check_ != nullptr) {
    const auto* best = check_->best();
    const int voices = best != nullptr ? applyPerfVoices(player_, *best) : 0;
    if (best != nullptr && (best->setup != check_->playerSetup() || voices > 0)) {
      applyPerfSetup(player_, best->setup);
      changed_ = true;
      juce::String applied = juce::String(describeSetup(best->setup));
      if (voices > 0) applied << ", " << TRANS("polyphony %1").replace("%1", juce::String(voices));
      status = TRANS("Applied: %1").replace("%1", applied);
    } else if (best != nullptr) {
      status = TRANS("Done. Your settings are the best measured.");
    }
    if (best != nullptr)
      player_.setLastPerformanceCheck("bench, " + juce::String(best->voices) + " voices (" +
                                      juce::String(describeSetup(best->setup)) + "), " +
                                      juce::String(describeConditions(busyPercent_, hottest_)) +
                                      (audio.isNotEmpty() ? ", audio " + audio : juce::String()));
  }
  if (audio.isNotEmpty()) {
    status << "\n" << TRANS("Audio: %1").replace("%1", audio);
    changed_ = true;
  }
  check_.reset();
  rig_.reset();
  if (bench_ != nullptr) {
    const auto settings = bench_->settingsFileFor(bench_->loadedOrganFile());
    bench_->releaseResources();
    bench_.reset();
    if (settings.existsAsFile()) settings.deleteFile();
    benchFolder().deleteRecursively();
  }
  phase_ = Phase::Done;
  progress_ = 1.0;
  secondsLeft_ = -1;
  say(status);
  if (onDone) onDone();
}

namespace {

class BenchCheckPanel final : public juce::Component {
public:
  explicit BenchCheckPanel(MasterpieceProcessor& p) : check(p) {
    intro.setText(TRANS("Masterpiece measures this computer on a generated organ, silently, for one or two "
                        "minutes: the engine settings that give the most voices, then the audio driver and "
                        "the smallest buffer that play with no stutter. Your organ stays as it is."),
                  juce::dontSendNotification);
    intro.setColour(juce::Label::textColourId, kText);
    intro.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(intro);
    status.setColour(juce::Label::textColourId, kDim);
    addAndMakeVisible(status);
    stop.setButtonText(TRANS("Stop"));
    stop.onClick = [this] {
      if (check.running()) check.stop();
      else if (auto* w = findParentComponentOfClass<juce::DocumentWindow>()) w->closeButtonPressed();
    };
    addAndMakeVisible(stop);
    undo.setButtonText(TRANS("Restore previous settings"));
    undo.onClick = [this] {
      check.restorePrevious();
      undo.setVisible(false);
    };
    addChildComponent(undo);
    addAndMakeVisible(bar);
    left.setColour(juce::Label::textColourId, kDim);
    left.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(left);
    conditions.setJustificationType(juce::Justification::topLeft);
    conditions.setColour(juce::Label::textColourId, kDim);
    addAndMakeVisible(conditions);
    check.onConditions = [this](const juce::String& s, bool warning) {
      conditions.setText(s, juce::dontSendNotification);
      conditions.setColour(juce::Label::textColourId, warning ? juce::Colour(0xffe8a33d) : kDim);
    };
    check.onStatus = [this](const juce::String& s) {
      status.setText(s, juce::dontSendNotification);
      shown = check.progress();
      const int s2 = check.secondsLeft();
      left.setText(s2 < 0 ? juce::String()
                          : TRANS("About %1 left").replace("%1", juce::String(s2 / 60) + ":" +
                                                                      juce::String(s2 % 60).paddedLeft('0', 2)),
                   juce::dontSendNotification);
    };
    check.onDone = [this] {
      shown = 1.0;
      left.setText({}, juce::dontSendNotification);
      stop.setButtonText(TRANS("Close"));
      undo.setVisible(check.changed());
    };
    setSize(500, 256);
  }
  void paint(juce::Graphics& g) override { g.fillAll(kBackground); }
  void resized() override {
    auto r = getLocalBounds().reduced(12);
    intro.setBounds(r.removeFromTop(56));
    r.removeFromTop(4);
    conditions.setBounds(r.removeFromTop(40));
    r.removeFromTop(4);
    status.setBounds(r.removeFromTop(58));
    r.removeFromTop(4);
    auto row = r.removeFromTop(20);
    left.setBounds(row.removeFromRight(130));
    bar.setBounds(row.withTrimmedRight(8));
    r.removeFromTop(8);
    auto buttons = r.removeFromTop(28);
    stop.setBounds(buttons.removeFromLeft(100));
    buttons.removeFromLeft(8);
    undo.setBounds(buttons.removeFromLeft(200));
  }
  BenchCheck check;
  double shown = 0.0;  // the bar reads it on its own timer
  juce::Label intro, conditions, status, left;
  juce::ProgressBar bar{shown};
  juce::TextButton stop, undo;
};

}  // namespace

BenchCheckWindow::BenchCheckWindow(MasterpieceProcessor& p)
    : juce::DocumentWindow(TRANS("Automatic setup"), kBackground, juce::DocumentWindow::closeButton) {
  setUsingNativeTitleBar(true);
  setContentOwned(new BenchCheckPanel(p), true);
  setResizable(false, false);
}

BenchCheckWindow::~BenchCheckWindow() { clearContentComponent(); }

void BenchCheckWindow::start() {
  if (auto* panel = dynamic_cast<BenchCheckPanel*>(getContentComponent())) panel->check.start();
}

bool BenchCheckWindow::running() const {
  auto* panel = dynamic_cast<BenchCheckPanel*>(getContentComponent());
  return panel != nullptr && panel->check.running();
}

void BenchCheckWindow::closeButtonPressed() {
  // Closed while it measures: stopped, the best so far kept.
  if (auto* panel = dynamic_cast<BenchCheckPanel*>(getContentComponent()))
    if (panel->check.running()) panel->check.stop();
  setVisible(false);
}

}  // namespace mp::ui
