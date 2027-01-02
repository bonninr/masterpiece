// SPDX-License-Identifier: GPL-3.0-only
#include "PerformanceCheckWindow.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <unordered_map>
#include <thread>

#include "../mp_core/TestSound.h"
#include "../mp_core/Utf8Path.h"

#include "LockUi.h"
#include "Mobile.h"
#include "Panels.h"
#include "Styles.h"
#include "TextRoom.h"
#include "UpdateCheck.h"

namespace mp::ui {

namespace {

const juce::Colour kBackground(0xff15171c);
const juce::Colour kText(0xffe6e8ec);
const juce::Colour kDim(0xff8a93a3);

int64_t nowMs() { return static_cast<int64_t>(juce::Time::getMillisecondCounterHiRes()); }

}  // namespace

ProcessorPerfRig::ProcessorPerfRig(MasterpieceProcessor& p) : proc_(p) {}

std::vector<Id> stopGateSwitches(const OrganModel& model, const std::set<Id>& candidates) {
  const auto links = readableSwitchLinkages(model.switchLinkages);
  std::unordered_map<Id, std::vector<const SwitchLinkage*>> into;
  for (const auto& l : links) into[l.destSwitchId].push_back(&l);
  const auto tremulant = [&model](Id sw) {
    const auto it = model.switches.find(sw);
    if (it != model.switches.end() && it->second.isTremulant) return true;
    for (const auto& [tid, t] : model.tremulants)
      if (t.controllingSwitchId == sw) return true;
    return false;
  };
  // Up the wiring from each stop's node: a switch reached through a
  // condition, or feeding one, gates the stop.
  std::map<Id, int> gated;
  for (const auto& [sid, stop] : model.stops) {
    if (stop.controllingSwitchId == 0) continue;
    std::set<Id> seen{stop.controllingSwitchId}, gates;
    std::vector<std::pair<Id, bool>> todo{{stop.controllingSwitchId, false}};
    for (size_t i = 0; i < todo.size() && i < 4096; ++i) {
      const auto [sw, viaCondition] = todo[i];
      if (viaCondition) gates.insert(sw);
      const auto it = into.find(sw);
      if (it == into.end()) continue;
      for (const SwitchLinkage* l : it->second) {
        if (l->sourceSwitchId != 0 && seen.insert(l->sourceSwitchId).second)
          todo.emplace_back(l->sourceSwitchId, viaCondition);
        if (l->conditionSwitchId != 0 && seen.insert(l->conditionSwitchId).second)
          todo.emplace_back(l->conditionSwitchId, true);
      }
    }
    for (Id g : gates) ++gated[g];
  }
  std::vector<Id> out;
  for (const auto& [sw, stops] : gated)
    if (stops >= 2 && candidates.count(sw) != 0 && !tremulant(sw)) out.push_back(sw);
  return out;
}

std::vector<PerformanceCheck::Option> ProcessorPerfRig::available(bool firstStart) {
  using O = PerformanceCheck::Option;
  // The order of the gains measured on each system (#1422): real-time
  // threads first everywhere; quick sleep next on a Mac, where it gives far
  // more voices on some machines, and last elsewhere, where it mostly loses.
 #if JUCE_MAC || JUCE_IOS
  const O order[] = {O::Realtime, O::QuickSleep, O::Chunks32, O::FixedShares, O::Prefetch,
                     O::Faster, O::EveryProcessor, O::Threads, O::BypassEffects};
 #elif JUCE_WINDOWS
  // Fixed shares won 11 of the 20 Windows and Linux cells, most of them on
  // Windows; prefetch 4/4 gave Windows up to 7%.
  const O order[] = {O::Realtime, O::FixedShares, O::Prefetch, O::Chunks32,
                     O::Faster, O::EveryProcessor, O::Threads, O::QuickSleep, O::BypassEffects};
 #else
  const O order[] = {O::Realtime, O::Chunks32, O::FixedShares, O::Prefetch,
                     O::Faster, O::EveryProcessor, O::Threads, O::QuickSleep, O::BypassEffects};
 #endif
  const bool many = MasterpieceProcessor::usableProcessors() > 1;
  std::vector<O> out;
  for (const O o : order) {
    if (o == O::Faster && simd::detect() == simd::Isa::None) continue;
    if (o == O::Realtime && !MasterpieceProcessor::realtimeThreadsSupported()) continue;
    if ((o == O::EveryProcessor || o == O::Threads || o == O::QuickSleep || o == O::FixedShares ||
         o == O::Chunks32) && !many)
      continue;
    // Bypassing the effects changes the sound: the player's choice alone.
    if (o == O::BypassEffects && firstStart) continue;
    out.push_back(o);
  }
  return out;
}

PerfSetup ProcessorPerfRig::save() {
  // Every pipe in memory first: a check of an organ half loaded measures the disk.
  proc_.finishLoadingSamples();
  setup_.faster = proc_.fasterEngine();
  setup_.realtime = proc_.realtimeThreads();
  setup_.everyProcessor = proc_.everyProcessor();
  setup_.quickSleep = proc_.quickSleep();
  setup_.sharing = proc_.renderSharing();
  setup_.prefetch = proc_.prefetchVoices();
  setup_.threads = proc_.renderThreadsChosen();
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
      stops_.push_back({e.stopId, proc_.stopOut(e.stopId), proc_.stopEngaged(e.stopId)});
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
    // The switches the stops wait on (#1581): Nancy's Anches are neither
    // couplers nor in its Tutti, and its reeds never spoke.
    std::set<Id> players;
    for (const auto& e : elements)
      if (e.kind == PlayerCombinations::ElementKind::Switch && leave.count(e.id) == 0) players.insert(e.id);
    for (Id sw : stopGateSwitches(proc_.organModel(), players))
      if (seen.insert(sw).second) switches_.emplace_back(sw, proc_.shownSwitchEngaged(sw));
    const auto suggestions = proc_.readyMadeSuggestions();
    if (!suggestions.empty() && suggestions.back().name == "Tutti") {
      const auto& drawn = suggestions.back().drawn;
      for (size_t i = 0; i < elements.size() && i < drawn.size(); ++i)
        if (elements[i].kind == PlayerCombinations::ElementKind::Switch && drawn[i] && seen.insert(elements[i].id).second)
          switches_.emplace_back(elements[i].id, proc_.shownSwitchEngaged(elements[i].id));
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
  // The computer's limit is what is measured, not the player's.
  proc_.liftPolyphonyForCheck(true);
  if (autoVoices_) proc_.setAutoVoiceLimit(false);
  for (const auto& s : stops_)
    if (!s.speaking) proc_.setStopEngaged(s.id, true);
  for (const auto& [id, on] : switches_)
    if (!on) proc_.setSwitchEngaged(id, true);
}

void ProcessorPerfRig::drawStops(int n) {
  n = std::clamp(n, 0, stopCount());
  for (int i = 0; i < stopCount(); ++i) {
    const Id id = order_[static_cast<size_t>(i)];
    if (proc_.shownStopEngaged(id) != (i < n)) proc_.setStopEngaged(id, i < n, true);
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
  if (proc_.renderThreadsChosen() != s.threads) proc_.setRenderThreadsChosen(s.threads);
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
  // Last: the settings file is the player's again.
  proc_.liftPolyphonyForCheck(false);
  const juce::ScopedLock lock(proc_.getCallbackLock());
  for (const auto& [id, on] : switches_)
    if (proc_.switchEngaged(id) != on) proc_.setSwitchEngaged(id, on);
  for (const auto& s : stops_) {
    // A stop that waited for its call waits again: in, and out once more.
    if (s.out && !s.speaking) proc_.setStopEngaged(s.id, false);
    if (proc_.stopOut(s.id) != s.out) proc_.setStopEngaged(s.id, s.out);
  }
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
  // Another organ's stops and keys: none of them to touch. Its effects are
  // its own too.
  stops_.clear();
  switches_.clear();
  order_.clear();
  keys_.clear();
  down_ = 0;
  engine_ = proc_.engineSwitch();
  setup_.bypassEffects = engine_.simpleWavOnly;
}

void applyPerfSetup(MasterpieceProcessor& p, const PerfSetup& s, bool effects) {
  if (p.fasterEngine() != s.faster) p.setFasterEngine(s.faster);
  if (p.realtimeThreads() != s.realtime && MasterpieceProcessor::realtimeThreadsSupported())
    p.setRealtimeThreads(s.realtime);
  if (p.everyProcessor() != s.everyProcessor) p.setEveryProcessor(s.everyProcessor);
  if (p.quickSleep() != s.quickSleep) p.setQuickSleep(s.quickSleep);
  if (p.renderSharing() != s.sharing) p.setRenderSharing(s.sharing);
  if (p.prefetchVoices() != s.prefetch) p.setPrefetchVoices(s.prefetch);
  if (p.renderThreadsChosen() != s.threads) p.setRenderThreadsChosen(s.threads);
  auto sw = p.engineSwitch();
  if (effects && sw.simpleWavOnly != s.bypassEffects) {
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
    case O::Threads: return juce::String("Render threads") + " " + juce::String(r.setup.threads);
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

// How the ranks were loaded, in English: sample size, mono or stereo,
// compression, streaming (#1579).
static juce::String loadingSummary(const MasterpieceProcessor& p) {
  juce::StringArray parts;
  parts.add(p.loadMono() ? "mono" : p.monoPedal() ? "mono pedal" : "stereo");
  if (p.shortReleases()) parts.add("short releases");
  switch (p.sampleStorage()) {
    case SampleStorage::Float32: parts.add("32-bit float samples"); break;
    case SampleStorage::Int24: parts.add("24-bit samples"); break;
    case SampleStorage::Int20: parts.add("20-bit samples"); break;
    case SampleStorage::Int16: parts.add("16-bit samples"); break;
  }
  if (p.codeSamples()) {
    juce::String c = juce::String("compression ") + splitRiceLevelName(p.codeLevel());
    if (p.codeLossy() == LossyLevel::Light) c << ", lossy light";
    if (p.codeLossy() == LossyLevel::Max) c << ", lossy max";
    parts.add(c);
  } else {
    parts.add("no compression");
  }
  if (p.streamReleases())
    parts.add(p.streamHeadPercent() > 0
                  ? "releases streamed after the first " + juce::String(p.streamHeadPercent()) + "%"
                  : juce::String("releases streamed"));
  else
    parts.add("releases in memory");
  if (p.sparseEvery() > 1) parts.add("sparse 1 in " + juce::String(p.sparseEvery()));
  return parts.joinIntoString(", ");
}

// The tuning panel's names for the sound realism, in English for a report.
static juce::String soundRealismName(int tier) {
  return tier >= 3 ? juce::String("Most realistic") : tier == 2 ? juce::String("Balanced") : juce::String("Fastest");
}

// In English, for an issue.
juce::String perfCheckReport(const MasterpieceProcessor& p, const PerformanceCheck& c) {
  juce::String out;
  out << juce::String("Performance check") << "\n";
  out << juce::String("Organ") << ": " << juce::String::fromUTF8(p.organModel().organName.c_str()) << "\n";
  out << juce::String("Build") << ": " << buildLabel() << "\n";
  const auto isa = simd::detect();
  const juce::String cpu = juce::SystemStats::getCpuModel().trim();
  out << juce::String("Operating system") << ": " << juce::SystemStats::getOperatingSystemName() << "\n";
  out << juce::String("CPU") << ": " << (cpu.isNotEmpty() ? cpu + ", " : juce::String()) << MasterpieceProcessor::usableProcessors()
      << " " << juce::String("logical processors")
      << (isa != simd::Isa::None ? juce::String(", ") + simd::isaName(isa) : juce::String()) << "\n";
  const double rate = p.getSampleRate();
  const int block = p.getBlockSize();
  if (rate > 0.0 && block > 0)
    out << juce::String("Audio") << ": " << juce::String(rate, 0) << " Hz, " << block << " " << juce::String("frames a block") << " ("
        << juce::String(1000.0 * block / rate, 1) << " ms)\n";
  out << juce::String("Voice limit") << ": " << p.voicePool() << "\n";
  // The player's sound settings that change the voices a computer plays
  // (#1622), so two reports compare like with like.
  out << juce::String("Polyphony limit") << ": " << p.polyphonyLimit()
      << (p.autoVoiceLimit() ? juce::String(", automatic limit on") : juce::String()) << "\n";
  out << juce::String("Prefetch") << ": "
      << (p.prefetchVoices() > 0 ? juce::String(p.prefetchVoices()) + " voices ahead" : juce::String("off")) << "\n";
  out << juce::String("Sound realism") << ": " << soundRealismName(p.windRealism()) << "\n";
  if (std::abs(p.pipeFlow() - 1.0f) > 0.001f)
    out << juce::String("Pipe wind flow") << ": " << juce::roundToInt(100.0f * p.pipeFlow()) << "%\n";
  if (std::abs(p.windDarkening() - 1.0f) > 0.001f)
    out << juce::String("Wind darkening") << ": " << juce::roundToInt(100.0f * p.windDarkening()) << "%\n";
  if (p.pipeDetuneCents() > 0.0f || p.windSwayCents() > 0.0f || p.pipeDriftCents() > 0.0f)
    out << juce::String("Unevenness") << ": detune " << juce::String(p.pipeDetuneCents(), 1) << ", sway "
        << juce::String(p.windSwayCents(), 1) << ", drift " << juce::String(p.pipeDriftCents(), 1) << " cents\n";
  out << juce::String("Loading") << ": " << loadingSummary(p) << "\n\n";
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
  // The render threads your settings used, for the series of counts (#1684).
  if (!c.runs().empty() && c.runs().front().threadsUsed > 0)
    out << juce::String("Render threads") << ": " << c.runs().front().threadsUsed
        << (c.playerSetup().threads > 0 ? juce::String() : juce::String(" (automatic)")) << "\n";
  // Two runs of the same settings apart: the share of a gain that is the
  // computer's own variation.
  if (const int spread = c.spreadPercent(); spread > PerformanceCheck::kGainPercent)
    out << juce::String("Your settings measured %1 and %2 voices, %3% apart. A setup counts as better above that "
                        "spread.")
               .replace("%1", juce::String(c.runs().front().voices))
               .replace("%2", juce::String(c.runs().back().option == PerformanceCheck::Option::Again
                                               ? c.runs().back().voices
                                               : c.runs().front().voices))
               .replace("%3", juce::String(spread))
        << "\n";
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
    if (check_ == nullptr || check_->running() || settingsHeld(proc_)) return;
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
  setStyledColour(table_, juce::TextEditor::textColourId, kText);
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

void PerformanceCheckPanel::paint(juce::Graphics& g) { g.fillAll(tone(kBackground)); }

void PerformanceCheckPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  intro_.setBounds(r.removeFromTop(70));
  r.removeFromTop(6);
  auto row = r.removeFromTop(28);
  layAcross(row, 8, {{&start_, roomFor(start_, 100, 28)}, {&apply_, roomFor(apply_, 190, 28)}, {&copy_, roomFor(copy_, 120, 28)}});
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

void PerformanceCheckWindow::stop() {
  if (auto* panel = dynamic_cast<PerformanceCheckPanel*>(getContentComponent()))
    if (panel->checking()) panel->stopCheck();
}

void PerformanceCheckWindow::closeButtonPressed() {
  // Closed while it plays: stopped, the player's settings back.
  stop();
  showFloating(*this, false, false);
}

// ---- The first-start check on the bench organ ----

namespace {

// Writes the bench organ and loads it into the bench engine, off the message
// thread.
class BenchPreparer final : public juce::Thread {
public:
  BenchPreparer(MasterpieceProcessor& bench, juce::File folder, BenchOrganOptions organ, std::atomic<bool>& cancelled)
      : juce::Thread("performance bench"), bench_(bench), folder_(std::move(folder)), options_(organ),
        cancelled_(cancelled) {}
  void run() override {
    const auto made = writeBenchOrgan(folder_.getFullPathName().toStdString(), options_,
                                      [this](double) { return !cancelled_.load() && !threadShouldExit(); });
    if (!made.ok) {
      error = made.error;
    } else if (!cancelled_.load()) {
      organ = juce::File(juce::String(utf8Of(made.organFile)));
      const auto loaded = bench_.loadOrgan(organ);
      if (!loaded.ok) error = juce::String(loaded.error);
    }
  }

  // To read once the thread has ended.
  juce::File organ;
  juce::String error;

private:
  MasterpieceProcessor& bench_;
  juce::File folder_;
  BenchOrganOptions options_;
  std::atomic<bool>& cancelled_;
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

// Renders the bench engine in the sound card's own calls (#1685), after the
// player's engine: the card, its driver and its audio thread are measured
// with the engine. Its output goes nowhere, and the card plays the player's
// engine alone.
class BenchCardCallback final : public juce::AudioIODeviceCallback {
public:
  explicit BenchCardCallback(MasterpieceProcessor& bench)
      : bench_(bench), buf_(2, std::max(8192, bench.getBlockSize())) {}
  void audioDeviceAboutToStart(juce::AudioIODevice* d) override {
    // Another rate or a larger block than the bench was prepared for: the
    // bench stops playing, and the check stops with the best so far.
    const bool fits = d != nullptr && std::abs(d->getCurrentSampleRate() - bench_.getSampleRate()) < 0.5 &&
                      d->getCurrentBufferSizeSamples() <= buf_.getNumSamples();
    if (!fits) changed_.store(true);
    last_ = 0;
  }
  void audioDeviceStopped() override { last_ = 0; }
  void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* out, int outs, int frames,
                                        const juce::AudioIODeviceCallbackContext&) override {
    for (int c = 0; c < outs; ++c)
      if (out[c] != nullptr) juce::FloatVectorOperations::clear(out[c], frames);
    if (changed_.load(std::memory_order_relaxed) || frames <= 0 || frames > buf_.getNumSamples()) return;
    // The card's own lateness: a call a block and a half after the one
    // before, whatever the engine's time.
    const auto now = juce::Time::getHighResolutionTicks();
    const double rate = bench_.getSampleRate();
    if (last_ != 0 && rate > 0.0 &&
        juce::Time::highResolutionTicksToSeconds(now - last_) > 1.5 * frames / rate)
      late_.fetch_add(1, std::memory_order_relaxed);
    last_ = now;
    juce::AudioBuffer<float> view(buf_.getArrayOfWritePointers(), buf_.getNumChannels(), frames);
    const juce::ScopedLock lock(bench_.getCallbackLock());
    bench_.processBlock(view, none_);
  }
  int64_t lateCalls() const { return late_.load(std::memory_order_relaxed); }
  bool changed() const { return changed_.load(std::memory_order_relaxed); }

private:
  MasterpieceProcessor& bench_;
  juce::AudioBuffer<float> buf_;
  juce::MidiBuffer none_;
  juce::int64 last_ = 0;
  std::atomic<int64_t> late_{0};
  std::atomic<bool> changed_{false};
};

juce::AudioDeviceManager* g_devices = nullptr;

// One folder per check: two windows, or the program and a plugin, that check
// at once would otherwise write and delete the same files while the other one
// reads them, and a sample file cut short under a reader crashes it.
juce::File newBenchFolder() {
  return juce::File::getSpecialLocation(juce::File::tempDirectory)
      .getChildFile("Masterpiece performance bench " +
                    juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()));
}

// Bench folders a closed or crashed process left behind, a day old or more.
void removeStaleBenchFolders() {
  const auto temp = juce::File::getSpecialLocation(juce::File::tempDirectory);
  const auto dayAgo = juce::Time::getCurrentTime() - juce::RelativeTime::days(1);
  for (const auto& f : temp.findChildFiles(juce::File::findDirectories, false, "Masterpiece performance bench*"))
    if (f.getLastModificationTime() < dayAgo) f.deleteRecursively();
}

}  // namespace

void setAudioDevices(juce::AudioDeviceManager* devices) { g_devices = devices; }
juce::AudioDeviceManager* audioDevices() { return g_devices; }

BenchCheck::BenchCheck(MasterpieceProcessor& player) : player_(player) {}

BenchCheck::~BenchCheck() {
  alive_->store(false);
  stopTimer();
  cancelled_ = true;
  if (phase_ == Phase::Preparing && bench_ != nullptr) bench_->cancelLoad();
  if (preparer_ != nullptr) preparer_->stopThread(-1);
  if (check_ != nullptr && check_->running()) check_->cancel();
  endMeasuring();
  removeBench();
}

// Nothing renders the bench engine once this returns.
void BenchCheck::endMeasuring() {
  stopTimer();
  if (pacer_ != nullptr) pacer_->stopThread(2000);
  pacer_.reset();
  detachCard();
}

// The engine and the organ it measured with, up to 400 MB on the disk.
void BenchCheck::removeBench() {
  check_.reset();
  rig_.reset();
  if (bench_ == nullptr) return;
  bench_->releaseResources();
  bench_.reset();
  folder_.deleteRecursively();
}

void BenchCheck::detachCard() {
  if (card_ == nullptr) return;
  if (auto* devices = audioDevices()) devices->removeAudioCallback(card_.get());
  card_.reset();
}

void BenchCheck::start() {
  if (running()) return;
  phase_ = Phase::Preparing;
  cancelled_ = false;
  const double rate = player_.getSampleRate() > 0.0 ? player_.getSampleRate() : 48000.0;
  const int block = player_.getBlockSize() > 0 ? player_.getBlockSize() : 256;
  previous_ = {player_.fasterEngine(), player_.realtimeThreads(), player_.everyProcessor(),
               player_.engineSwitch().simpleWavOnly, player_.quickSleep(), player_.renderSharing(),
               player_.prefetchVoices(), player_.renderThreadsChosen()};
  previousPolyphony_ = player_.polyphonyLimit();
  changed_ = false;
  folder_ = newBenchFolder();
  bench_ = std::make_unique<MasterpieceProcessor>();
  // The player's settings, read and never written: the limit and the options
  // tried here stood in the player's file afterwards.
  bench_->writeNothing();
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
  removeStaleBenchFolders();
  BenchOrganOptions organ =
      smallOrganForTest ? BenchOrganOptions{48000, 2, 1}
                        : benchOrganFor(juce::SystemStats::getNumCpus(), juce::SystemStats::getMemorySizeInMegabytes());
  organ.sampleRate = static_cast<int>(bench_->getSampleRate());
  preparer_ = std::make_unique<BenchPreparer>(*bench_, folder_, organ, cancelled_);
  // From here that engine is its loader's: none of its timers looks into it.
  bench_->announceLoad();
  preparer_->startThread(juce::Thread::Priority::low);
  startTimer(50);
}

void BenchCheck::prepared(const juce::File& organ, const juce::String& error) {
  if (cancelled_.load() || organ == juce::File() || error.isNotEmpty()) {
    if (error.isNotEmpty() && error != "cancelled")
      juce::Logger::writeToLog("performance check: the bench organ failed: " + error);
    finish();
    return;
  }
  // Past any voice limit: the check measures the computer.
  bench_->setPolyphonyLimit(MasterpieceProcessor::checkPolyphony());
  measure();
}

void BenchCheck::measure() {
  // An organ on its way into the player's engine keeps every processor busy,
  // and a polyphony measured beside it would be the player's from then on.
  if (player_.organLoading()) {
    phase_ = Phase::Waiting;
    startTimer(200);
    return;
  }
  // Through the sound card when it plays at the bench's rate (#1685); else
  // at the device's pace on a thread of its own, as in a plugin.
  auto* devices = audioDevices();
  auto* device = devices != nullptr ? devices->getCurrentAudioDevice() : nullptr;
  rig_ = std::make_unique<ProcessorPerfRig>(*bench_);
  if (player_.benchThroughCard() && device != nullptr && device->isPlaying() &&
      std::abs(device->getCurrentSampleRate() - bench_->getSampleRate()) < 0.5) {
    auto card = std::make_unique<BenchCardCallback>(*bench_);
    rig_->addLateSource([c = card.get()] { return c->lateCalls(); });
    card_ = std::move(card);
    devices->addAudioCallback(card_.get());
  } else {
    pacer_ = std::make_unique<BenchPacer>(*bench_, bench_->getSampleRate(), bench_->getBlockSize());
    pacer_->startThread(juce::Thread::Priority::highest);
  }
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
  if (phase_ == Phase::Preparing) {
    auto* work = static_cast<BenchPreparer*>(preparer_.get());
    if (work != nullptr && !work->isThreadRunning()) prepared(work->organ, work->error);
    return;
  }
  if (phase_ == Phase::Waiting) {
    measure();
    return;
  }
  if (check_ == nullptr) return;
  if (player_.organLoading()) {
    // From the start again once that organ is there.
    check_->cancel();
    endMeasuring();
    check_.reset();
    rig_.reset();
    progress_ = 0.0;
    secondsLeft_ = -1;
    say(TRANS("Preparing the automatic setup..."));
    measure();
    return;
  }
  if (nowMs() - lastHeatMs_ >= 2000) {
    lastHeatMs_ = nowMs();
    sampleConditions();
  }
  if (auto* card = dynamic_cast<BenchCardCallback*>(card_.get()); card != nullptr && card->changed()) {
    // The sound card changed under the check: the best so far.
    stop();
    say(TRANS("The sound card changed during the check. The best settings measured before stay applied."));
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
  finish();
}

void BenchCheck::restorePrevious() {
  if (running() || !changed_ || player_.organLoading()) return;
  applyPerfSetup(player_, previous_, false);
  player_.setPolyphonyLimit(previousPolyphony_);
  changed_ = false;
  say(TRANS("Your previous settings are back."));
}

void BenchCheck::stop() {
  if (!running()) return;
  cancelled_ = true;
  if (check_ != nullptr && check_->running()) check_->cancel();
  if (phase_ != Phase::Preparing) finish();
  // Preparing: prepared() finishes once the work stops.
  else if (bench_ != nullptr) bench_->cancelLoad();
}

void BenchCheck::finish() {
  const bool card = card_ != nullptr;
  endMeasuring();
  juce::String status = TRANS("Performance check stopped.");
  // Nothing is set on an engine that an organ is loading into.
  if (check_ != nullptr && !player_.organLoading()) {
    const auto* best = check_->best();
    const int voices = best != nullptr ? applyPerfVoices(player_, *best) : 0;
    if (best != nullptr && (best->setup != check_->playerSetup() || voices > 0)) {
      // The effects are the player's organ's, and were not tried.
      applyPerfSetup(player_, best->setup, false);
      changed_ = true;
      juce::String applied = juce::String(describeSetup(best->setup));
      if (voices > 0) applied << ", " << TRANS("polyphony %1").replace("%1", juce::String(voices));
      status = TRANS("Applied: %1").replace("%1", applied);
    } else if (best != nullptr) {
      status = TRANS("Done. Your settings are the best measured.");
    }
    if (best != nullptr)
      player_.setLastPerformanceCheck(juce::String(card ? "bench through the sound card, " : "bench, ") +
                                      juce::String(best->voices) + " voices (" +
                                      juce::String(describeSetup(best->setup)) + "), " +
                                      juce::String(describeConditions(busyPercent_, hottest_)));
  }
  removeBench();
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
                        "minutes, and sets the engine settings that give the most voices. Your organ and your "
                        "audio settings stay as they are."),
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
    // #1685: the sound card's part, on by default; the next check reads it.
    card.setButtonText(TRANS("Through the sound card"));
    card.setTooltip(TRANS("Plays the generated organ through the sound card at zero volume, so the check "
                          "includes the card and its driver. Turn it off when another program uses the card."));
    card.setToggleState(p.benchThroughCard(), juce::dontSendNotification);
    card.setColour(juce::ToggleButton::textColourId, kText);
    card.onClick = [this, &p] { p.setBenchThroughCard(card.getToggleState()); };
    addAndMakeVisible(card);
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
  void paint(juce::Graphics& g) override { g.fillAll(tone(kBackground)); }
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
    card.setBounds(buttons.removeFromRight(180));
  }
  BenchCheck check;
  double shown = 0.0;  // the bar reads it on its own timer
  juce::Label intro, conditions, status, left;
  juce::ProgressBar bar{shown};
  juce::TextButton stop, undo;
  juce::ToggleButton card;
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
