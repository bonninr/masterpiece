// Probes on a real sample set, for what a fixture cannot stand in for: a
// publisher's own wiring of couplers and crescendo. They run only when
// MP_PROBE_ODF names a definition, and pass with nothing to say otherwise:
//
//   MP_PROBE_ODF=/path/Friesach.Organ_Hauptwerk_xml mp_tests --only probe.real-set
//
// Each prints what it found, so a run on a set is a record of it.
#ifdef MP_TEST_HAS_AUDIO

#include "mp_ui/PerformanceCheckWindow.h"
#include "MpTest.h"
#include "../src/mp_archive/OrganArchive.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include <juce_dsp/juce_dsp.h>
#include "../src/mp_audio/DataFolder.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <set>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "../src/mp_audio/DataFolder.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <map>
#include <set>

namespace {

using mp::test::Category;

const char* probeDefinition() {
  const char* p = std::getenv("MP_PROBE_ODF");
  return p != nullptr && *p != 0 ? p : nullptr;
}

// The stops a player's registration holds: what the player draws and puts
// in. A stop the organ holds on itself (Alessandria's "GO Tuba 8'" on its
// hidden switch) is left as the organ sets it.
std::unordered_set<mp::Id> registrationStops(const mp::MasterpieceProcessor& proc) {
  std::unordered_set<mp::Id> out;
  for (const auto& e : proc.playerCombinations().elements())
    if (e.kind == mp::PlayerCombinations::ElementKind::Stop) out.insert(e.id);
  return out;
}

int mpEnvInt(const char* n, int d) { const char* v = std::getenv(n); return v != nullptr && *v != 0 ? std::atoi(v) : d; }
int mpBlock() { return mpEnvInt("MP_POLY_BLOCK", 256); }
double mpRate() { return mpEnvInt("MP_POLY_RATE", 48000); }
// MP_POLY_PACED: each block no sooner than a sound card asks for it. Fed one
// after the other with no pause, the real-time threads never rest, and the
// system takes the processor from them for milliseconds at a time (MMCSS
// leaves other programs a fifth of it, Linux a twentieth): late blocks no
// player hears.
class Pace {
public:
  explicit Pace(double blockMs)
    : block_(std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(blockMs))) {}
  void wait() {
    if (!on_) return;
    while (Clock::now() < due_) std::this_thread::sleep_for(std::chrono::microseconds(50));
    due_ = std::max(due_ + block_, Clock::now());
  }

private:
  using Clock = std::chrono::steady_clock;
  const bool on_ = std::getenv("MP_POLY_PACED") != nullptr;
  const Clock::duration block_;
  Clock::time_point due_ = Clock::now();
};

// The process's processor time, user and kernel, in seconds. clock() counts
// wall time on Windows, and the load's "cores" read 1.0 there (#1595).
double mpProcessSeconds() {
#if JUCE_WINDOWS
  FILETIME made, ended, kernel, user;
  if (GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user) == 0) return 0.0;
  const auto ticks = [](const FILETIME& t) {
    return static_cast<double>((static_cast<uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime);
  };
  return (ticks(kernel) + ticks(user)) * 1.0e-7;
#else
  return static_cast<double>(std::clock()) / CLOCKS_PER_SEC;
#endif
}

struct Rig {
  mp::MasterpieceProcessor proc;
  juce::AudioBuffer<float> buf{2, mpBlock()};
  mp::MasterpieceProcessor::LoadResult last;
  void block(const juce::MidiBuffer& m = {}) {
    buf.clear();
    juce::MidiBuffer copy(m);
    proc.processBlock(buf, copy);
  }
  void blocks(int n) {
    for (int i = 0; i < n; ++i) block();
  }
  bool load(const char* path) {
    proc.setRateAndBufferSizeDetails(mpRate(), mpBlock());  // as a host does: timed linkages run on it
    proc.prepareToPlay(mpRate(), mpBlock());
    juce::File odf(juce::String::fromUTF8(path));
    // A package as it ships: opened, and its first definition played from
    // the archive.
    if (odf.hasFileExtension(".rar")) {
      juce::String error;
      const auto definitions = proc.openPackagedOrgan(odf, error);
      if (definitions.isEmpty()) {
        std::printf("    package did not open: %s\n", error.toRawUTF8());
        return false;
      }
      odf = definitions[0];
      std::printf("    package definition: %s\n", odf.getFileName().toRawUTF8());
    }
    // The sets probed here are licensed on this machine.
    proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
    // MP_PROBE_MAX_FRAMES: each sample cut to that length, so a set larger
    // than this machine's memory loads whole.
    if (std::getenv("MP_POLY_NOWINDMODEL") != nullptr) {
      auto sw = proc.engineSwitch();
      sw.enableWindModel = false;
      proc.setEngineSwitch(sw);
    }
    const char* cap = std::getenv("MP_PROBE_MAX_FRAMES");
    // How long the load takes, and how many cores it kept busy.
    const auto loadStart = std::chrono::steady_clock::now();
    const double loadCpu = mpProcessSeconds();
    last = proc.loadOrgan(odf, cap != nullptr ? std::atoll(cap) : 0, false);
    proc.finishLoadingSamples();  // the probe plays faster than the clock
    {
      const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - loadStart).count();
      const double cpu = mpProcessSeconds() - loadCpu;
      std::printf("    load: %.1f s, %d samples, %.0f samples/s, processor %.1f s (%.1f cores)\n", wall,
                  last.samples.loaded, wall > 0 ? last.samples.loaded / wall : 0.0, cpu, wall > 0 ? cpu / wall : 0.0);
    }
    if (!last.ok) return false;
    std::printf("    samples %d of %d, missing %d, licence-held %d, failed %d\n", last.samples.loaded, last.samples.wanted,
                last.samples.missing, last.samples.licensed, last.samples.failed);
    if (last.incomplete) std::printf("    load stopped early: limit %lld MB, samples %lld MB, free %lld MB, reserve %lld MB\n", static_cast<long long>(last.limitBytes >> 20), static_cast<long long>(last.samplesBytes >> 20), static_cast<long long>(last.freeBytes >> 20), static_cast<long long>(last.reserveBytes >> 20));
    blocks(1200);  // the blower and the start-up chains, 6 s
    return true;
  }
  // Tone pipes heard: their voices. A set whose samples are not on this
  // machine sounds nothing, and there the pallets of tone pipes open stand in
  // (on a set whose pallets open with the key whatever is drawn, as
  // Friesach's do, they say nothing).
  struct Heard {
    int voices = 0;
    int pallets = 0;
  };
  Heard tonePipes() const {
    Heard h;
    h.voices = proc.soundingTonePipes();
    for (const auto& [rankId, rank] : proc.organModel().ranks) {
      (void)rankId;
      if (rank.isNoise || rank.noiseEffect) continue;
      for (const auto& pipe : rank.pipes)
        if (pipe.palletSwitchId != 0 && proc.switchEngaged(pipe.palletSwitchId)) ++h.pallets;
    }
    return h;
  }
};


template <class P> auto polyAutoOff(P& p, int) -> decltype(p.setAutoVoiceLimit(false), void()) { p.setAutoVoiceLimit(false); }
template <class P> void polyAutoOff(P&, long) {}
template <class P> auto polyLift(P& p, int) -> decltype(p.liftPolyphonyForCheck(true), void()) { p.liftPolyphonyForCheck(true); }
template <class P> void polyLift(P&, long) {}

// Polyphony on a real set, the same on every version: every speaking stop
// drawn, a chord over every manual from the middle out, played over MIDI.
class RealSetPolyphonyProbe final : public mp::test::Test {
public:
  RealSetPolyphonyProbe() : Test("probe.real-set.polyphony", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    juce::MessageManager::getInstance();
    // Settings in a folder of the probe's own: the player's are never touched.
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-poly-data");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    Rig r;
    // A few stops of each division (MP_POLY_STOPS, 4 by default), and only
    // their ranks loaded, so a large set fits in memory.
    const char* per = std::getenv("MP_POLY_STOPS");
    const int perDivision = per != nullptr ? std::atoi(per) : 4;
    // The choice on a processor of its own: a graphics-only load leaves the
    // one that plays without its wiring.
    auto pre = std::make_unique<mp::MasterpieceProcessor>();
    pre->setRateAndBufferSizeDetails(mpRate(), mpBlock());
    pre->prepareToPlay(mpRate(), mpBlock());
    MP_CHECK(pre->loadOrgan(juce::File(juce::String::fromUTF8(path)), 0, true).ok, "the definition reads");
    std::set<mp::Id> chosen, keep;
    std::set<std::string> chosenNames;
    std::map<mp::Id, int> taken;
    for (const auto& s : pre->stopList()) {
      if (!s.playable || s.control || taken[s.divisionId] >= perDivision) continue;
      const auto it = pre->organModel().stops.find(s.stopId);
      if (it == pre->organModel().stops.end()) continue;
      std::set<mp::Id> ranks;
      for (const auto& e : it->second.ranks) { ranks.insert(e.rankId); if (e.alternateRankId) ranks.insert(e.alternateRankId); }
      if (it->second.hintPrimaryRankId) ranks.insert(it->second.hintPrimaryRankId);
      bool tonal = false;
      for (mp::Id id : ranks) {
        const auto rk = pre->organModel().ranks.find(id);
        if (rk != pre->organModel().ranks.end() && !rk->second.isNoise && !rk->second.noiseEffect) tonal = true;
      }
      if (!tonal) continue;
      ++taken[s.divisionId];
      chosen.insert(s.stopId);
      chosenNames.insert(s.name);
      keep.insert(ranks.begin(), ranks.end());
      std::printf("    poly: stop %s (division %d)\n", s.name.c_str(), (int)s.divisionId);
    }
    std::set<mp::Id> excluded;
    for (const auto& [id, rank] : pre->organModel().ranks)
      if (keep.count(id) == 0) excluded.insert(id);
    std::printf("    poly: %d stops, %d ranks loaded, %d left out\n", (int)chosen.size(), (int)keep.size(), (int)excluded.size());
    pre.reset();
    r.proc.setExcludedRanks(excluded);
    if (std::getenv("MP_POLY_TUNE") != nullptr) r.proc.setTuneAtLoad(true);
    if (std::getenv("MP_POLY_STREAM") != nullptr) r.proc.setStreamReleases(true);
    // The sound realism step, before the load: Fastest retunes at load.
    // As every organ's default: a load puts back the default, not the value in force.
    if (const char* tier = std::getenv("MP_POLY_REALISM")) {
      data.getChildFile("settings.mpglobal").replaceWithText(juce::String("windrealism ") + tier + "\n");
      r.proc.loadGlobalDefaults();
    }
    // MP_POLY_COMPRESS: the compression level's name; plain without it.
    if (const char* level = std::getenv("MP_POLY_COMPRESS")) {
      mp::SplitRiceLevel l = mp::SplitRiceLevel::Medium;
      MP_CHECK(mp::splitRiceLevelFromName(level, l), std::string("a compression level: ") + level);
      r.proc.setCodeSamples(true);
      r.proc.setCodeLevel(l);
    }
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    // MP_POLY_REVERB: seconds of a decaying noise as the main output's reverb.
    if (const int seconds = mpEnvInt("MP_POLY_REVERB", 0); seconds > 0) {
      const auto ir = data.getChildFile("reverb.wav");
      const int frames = static_cast<int>(mpRate()) * seconds;
      juce::AudioBuffer<float> hall(2, frames);
      juce::Random random(1);
      for (int c = 0; c < 2; ++c)
        for (int i = 0; i < frames; ++i)
          hall.setSample(c, i, 0.2f * (random.nextFloat() * 2.0f - 1.0f) *
                                   std::exp(-6.9f * static_cast<float>(i) / static_cast<float>(frames)));
      {
        juce::WavAudioFormat format;
        std::unique_ptr<juce::AudioFormatWriter> writer(
            format.createWriterFor(new juce::FileOutputStream(ir), mpRate(), 2, 24, {}, 0));
        MP_CHECK(writer != nullptr, "the reverb's file opens");
        writer->writeFromAudioSampleBuffer(hall, 0, frames);
      }
      r.proc.setBusReverb(1, ir.getFullPathName().toStdString(), 0.3f, true);
    }
    r.proc.setPolyphonyLimit(16384);
    if (std::getenv("MP_POLY_NOWIND") != nullptr) r.proc.setWindDepth(0.0);
    if (const char* pf = std::getenv("MP_POLY_PREFETCH")) r.proc.setPrefetchVoices(std::atoi(pf));
    if (std::getenv("MP_POLY_EVERY")) r.proc.setEveryProcessor(mpEnvInt("MP_POLY_EVERY", 1) != 0);
    if (std::getenv("MP_POLY_RT")) r.proc.setRealtimeThreads(mpEnvInt("MP_POLY_RT", 0) != 0);
    if (std::getenv("MP_POLY_QUICK")) r.proc.setQuickSleep(mpEnvInt("MP_POLY_QUICK", 0) != 0);
    if (std::getenv("MP_POLY_SHARING")) r.proc.setRenderSharing(mpEnvInt("MP_POLY_SHARING", 0));
    if (std::getenv("MP_POLY_BIND")) r.proc.setBindThreads(mpEnvInt("MP_POLY_BIND", 0) != 0);
    if (std::getenv("MP_POLY_THREADS")) r.proc.setRenderThreadsChosen(mpEnvInt("MP_POLY_THREADS", 0));
    std::printf("    poly: config block %d rate %.0f threads %d (chosen %d) rt %d quick %d sharing %d bind %d prefetch %d\n", mpBlock(), mpRate(),
                r.proc.renderThreadCount(), r.proc.renderThreadsChosen(), (int)r.proc.realtimeThreads(), (int)r.proc.quickSleep(),
                r.proc.renderSharing(), (int)r.proc.bindThreads(), r.proc.prefetchVoices());
    polyAutoOff(r.proc, 0);
    polyLift(r.proc, 0);
    // Ids of the full load: the first, graphics-only load numbered them its own way.
    chosen.clear();
    for (const auto& s : r.proc.stopList())
      if (chosenNames.count(s.name) != 0) chosen.insert(s.stopId);
    // The organ's machinery first, as a player switches it on: on Sherborne
    // the stop action works only once the Blower runs. Tremulants and
    // couplers stay off.
    {
      const auto& m0 = r.proc.organModel();
      int machinery = 0;
      for (const auto& e : r.proc.stopList()) {
        if (!e.playable || e.control || chosen.count(e.stopId) != 0) continue;
        const auto st = m0.stops.find(e.stopId);
        if (st == m0.stops.end()) continue;
        bool tonal = false;
        for (const auto& rr : st->second.ranks) {
          const auto rk = m0.ranks.find(rr.rankId);
          if (rk != m0.ranks.end() && !rk->second.isNoise && !rk->second.noiseEffect) tonal = true;
        }
        if (tonal) continue;
        const auto sw = m0.switches.find(st->second.controllingSwitchId);
        if (sw != m0.switches.end() && (sw->second.isTremulant || sw->second.isCoupler)) continue;
        r.proc.setStopEngaged(e.stopId, true);
        ++machinery;
      }
      r.blocks(200);
      // Sherborne's knobs reach their stops through delay relays: time, then
      // a second pull for any the first did not reach.
      for (mp::Id id : chosen) r.proc.setStopEngaged(id, true);
      r.blocks(400);
      for (mp::Id id : chosen)
        if (!r.proc.stopEngaged(id)) r.proc.setStopEngaged(id, true);
      r.blocks(400);
      int on = 0;
      for (mp::Id id : chosen) on += r.proc.stopEngaged(id) ? 1 : 0;
      std::printf("    poly: %d machinery stops, %d of %d chosen stops drawn\n", machinery, on, (int)chosen.size());
    }
    // MP_POLY_TREM=1: every tremulant on, by the switch that works it.
    if (mpEnvInt("MP_POLY_TREM", 0) != 0) {
      int on = 0;
      for (const auto& [id, trem] : r.proc.organModel().tremulants) {
        if (trem.controllingSwitchId == 0) continue;
        r.proc.setSwitchEngaged(trem.controllingSwitchId, true);
        r.blocks(2);
        on += r.proc.switchEngaged(trem.controllingSwitchId) ? 1 : 0;
      }
      std::printf("    poly: %d tremulants on\n", on);
    }
    r.blocks(40);
    const auto& model = r.proc.organModel();
    std::vector<std::pair<int, int>> keys;  // channel, note
    std::map<int, std::vector<int>> byCh;
    int ch = 0;
    r.proc.clearChannelAssignments();
    for (const auto& [id, kb] : model.keyboards) {
      if (!kb.accessibleForInput || ch >= 16) continue;
      ++ch;
      r.proc.setKeyboardForChannel(ch, id);
      const int n = kb.numKeys > 0 ? kb.numKeys : 54, mid = n / 2;
      const int firstNote = kb.numKeys > 0 ? kb.firstMidiNote : 36;
      for (int step = 0; step < n; ++step) {
        const int i = (step % 2 == 0) ? mid + step / 2 : mid - (step + 1) / 2;
        if (i >= 0 && i < n) byCh[ch].push_back(firstNote + i);
      }
    }
    for (size_t i = 0;; ++i) {
      bool any = false;
      for (const auto& [c, notes] : byCh)
        if (i < notes.size()) { keys.push_back({c, notes[i]}); any = true; }
      if (!any) break;
    }
    const double blockMs = mpBlock() * 1000.0 / mpRate();
    Pace pace(blockMs);
    std::printf("    poly: retuned samples %d\n", (int)r.proc.retunedSamples());
    std::printf("    poly: manuals %d keys %d block %.3f ms\n", ch, (int)keys.size(), blockMs);
    int down = 0;
    for (int k = 2; k <= (int)keys.size(); k = k < 16 ? k + 2 : k + std::max(4, k / 6)) {
      juce::MidiBuffer m;
      for (; down < k; ++down) m.addEvent(juce::MidiMessage::noteOn(keys[down].first, keys[down].second, (juce::uint8)100), 0);
      r.block(m);
      r.blocks(150);
      int most = 0;
      double total = 0.0, worst = 0.0;
      const int n = 400;
      for (int i = 0; i < n; ++i) {
        pace.wait();
        const auto t0 = std::chrono::steady_clock::now();
        r.block();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        total += ms;
        worst = std::max(worst, ms);
        most = std::max(most, r.proc.soundingVoices());
      }
      const double mean = total / n;
      std::printf("    poly: %3d keys %6d voices load %5.1f%% worst %5.1f%%\n", k, most, 100.0 * mean / blockMs,
                  100.0 * worst / blockMs);
      std::fflush(stdout);
      if (mean > blockMs) break;
    }
    // Past every key: the keys struck again and again, faster each round,
    // so release tails pile up on top of the held chord.
    // MP_POLY_RESTRIKE=0 holds the chord: the variable's presence alone
    // struck the keys again (#1595).
    if (mpEnvInt("MP_POLY_RESTRIKE", 0) != 0) {
      // A few keys at a time, round the keyboard: release tails pile up
      // slowly, and each window of 64 blocks reports its voices and load.
      int next = 0, most = 0, n = 0;
      double total = 0.0, worst = 0.0;
      // Late blocks: alone (one block of output buffering), the longest run
      // in a row, and with two and three blocks queued, where a slow block
      // borrows time from the fast ones after it (the time owed runs on).
      int late = 0, run = 0, longest = 0, late2 = 0, late3 = 0;
      double owed2 = 0.0, owed3 = 0.0;
      for (int b = 0; b < 64 * 200; ++b) {
        juce::MidiBuffer m;
        // MP_POLY_KEYS: keys struck again every fourth block (4 by default).
        static const int restrikeKeys = std::getenv("MP_POLY_KEYS") != nullptr ? std::atoi(std::getenv("MP_POLY_KEYS")) : 4;
        if (b % 4 == 0)
          for (int j = 0; j < restrikeKeys; ++j, next = (next + 1) % down) {
            m.addEvent(juce::MidiMessage::noteOff(keys[next].first, keys[next].second), 0);
            m.addEvent(juce::MidiMessage::noteOn(keys[next].first, keys[next].second, (juce::uint8)100), 1);
          }
        pace.wait();
        const auto t0 = std::chrono::steady_clock::now();
        r.block(m);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        total += ms;
        worst = std::max(worst, ms);
        if (ms > blockMs) { ++late; longest = std::max(longest, ++run); } else run = 0;
        owed2 = std::max(0.0, owed2 + ms - blockMs);
        if (owed2 > blockMs) { ++late2; owed2 = blockMs; }
        owed3 = std::max(0.0, owed3 + ms - blockMs);
        if (owed3 > 2.0 * blockMs) { ++late3; owed3 = 2.0 * blockMs; }
        ++n;
        most = std::max(most, r.proc.soundingVoices());
        if (n == 64) {
          const double mean = total / n;
          // The voices whose pitch the wind holds away from the recorded one:
          // more than a twentieth of a cent, which the engine interpolates.
          int off = 0;
          for (int i = 0; i < r.proc.voiceEngine().poolSize(); ++i)
            if (const auto& v = r.proc.voiceEngine().voice(i); v.phase != mp::VoicePhase::Idle)
              off += std::fabs(v.heldWindPitch - 1.0) > 2.9e-5 ? 1 : 0;
          std::printf("    poly: restrike %6d voices load %5.1f%% worst %5.1f%% late %d/64 run %d late2 %d late3 %d off pitch %d\n",
                      most, 100.0 * mean / blockMs, 100.0 * worst / blockMs, late, longest, late2, late3, off);
          late = longest = late2 = late3 = 0;
          std::fflush(stdout);
          if (mean > blockMs && std::getenv("MP_POLY_NOBREAK") == nullptr) break;
          most = n = 0;
          total = worst = 0.0;
        }
      }
    }
    juce::MidiBuffer off;
    for (int i = 0; i < down; ++i) off.addEvent(juce::MidiMessage::noteOff(keys[i].first, keys[i].second), 0);
    r.block(off);
  }
};
static RealSetPolyphonyProbe g_realSetPolyphony;

// The pipes' voicing shelves and harmonic levels filtered into the samples at
// load against run by the voices (#1749), on a real set: a few stops of each
// division (MP_POLY_STOPS, 2 by default) and a chord on every manual, held
// and let go, rendered twice with the filters in the voices, to show the
// render repeats, and once with them in the samples.
class RealSetShelvesProbe final : public mp::test::Test {
public:
  RealSetShelvesProbe() : Test("probe.real-set.shelves-at-load", Category::Functional) {}
  static void setBake(const char* v) {
#ifdef _WIN32
    _putenv_s("MP_FEAT_BAKE_SHELVES", v);
#else
    setenv("MP_FEAT_BAKE_SHELVES", v, 1);
#endif
  }
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    juce::MessageManager::getInstance();
    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-shelves-data");
    data.deleteRecursively();
    data.createDirectory();
    mp::setDataFolder(data);
    const int perDivision = mpEnvInt("MP_POLY_STOPS", 2);
    std::set<std::string> chosenNames;
    std::set<mp::Id> excluded;
    {
      auto pre = std::make_unique<mp::MasterpieceProcessor>();
      pre->setRateAndBufferSizeDetails(mpRate(), mpBlock());
      pre->prepareToPlay(mpRate(), mpBlock());
      MP_CHECK(pre->loadOrgan(juce::File(juce::String::fromUTF8(path)), 0, true).ok, "the definition reads");
      std::set<mp::Id> keep;
      std::map<mp::Id, int> taken;
      for (const auto& s : pre->stopList()) {
        if (!s.playable || s.control || taken[s.divisionId] >= perDivision) continue;
        const auto it = pre->organModel().stops.find(s.stopId);
        if (it == pre->organModel().stops.end()) continue;
        std::set<mp::Id> ranks;
        for (const auto& e : it->second.ranks) { ranks.insert(e.rankId); if (e.alternateRankId) ranks.insert(e.alternateRankId); }
        // A tonal rank whose middle pipe's sample is on disk: a demo set
        // defines stops it holds no samples for.
        bool tonal = false;
        for (mp::Id id : ranks) {
          const auto rk = pre->organModel().ranks.find(id);
          if (rk == pre->organModel().ranks.end() || rk->second.isNoise || rk->second.noiseEffect ||
              rk->second.pipes.empty())
            continue;
          const auto& pipe = rk->second.pipes[rk->second.pipes.size() / 2];
          if (pipe.layers.empty() || pipe.layers.front().attacks.empty()) continue;
          const auto& ref = pipe.layers.front().attacks.front().sample;
          std::string rel = ref.fileName, dir = std::to_string(ref.installationPackageId);
          std::replace(rel.begin(), rel.end(), '\\', '/');
          dir.insert(0, dir.size() < 6 ? 6 - dir.size() : 0, '0');
          if (juce::File(juce::String::fromUTF8(pre->organRootDir().c_str()))
                  .getChildFile(juce::String::fromUTF8(("OrganInstallationPackages/" + dir + "/" + rel).c_str()))
                  .existsAsFile())
            tonal = true;
        }
        if (!tonal) continue;
        ++taken[s.divisionId];
        chosenNames.insert(s.name);
        keep.insert(ranks.begin(), ranks.end());
      }
      for (const auto& [id, rank] : pre->organModel().ranks)
        if (keep.count(id) == 0) excluded.insert(id);
    }
    std::printf("    shelves: stops");
    for (const auto& n : chosenNames) std::printf(" | %s", n.c_str());
    std::printf("\n");
    struct Pass {
      std::vector<float> out;
      size_t shelved = 0, retuned = 0;
    };
    const auto pass = [&](const char* bake) {
      setBake(bake);
      Pass p;
      Rig r;
      r.proc.setExcludedRanks(excluded);
      r.proc.setTuneAtLoad(true);
      r.proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
      MP_CHECK(r.load(path), std::string("the set loads: ") + path);
      p.shelved = r.proc.shelvedSamples();
      p.retuned = r.proc.retunedSamples();
      for (const auto& s : r.proc.stopList())
        if (chosenNames.count(s.name) != 0) r.proc.setStopEngaged(s.stopId, true);
      r.blocks(400);
      std::vector<std::pair<int, int>> keys;
      int ch = 0;
      r.proc.clearChannelAssignments();
      for (const auto& [id, kb] : r.proc.organModel().keyboards) {
        if (!kb.accessibleForInput || ch >= 16) continue;
        ++ch;
        r.proc.setKeyboardForChannel(ch, id);
        const int first = kb.numKeys > 0 ? kb.firstMidiNote : 36, n = kb.numKeys > 0 ? kb.numKeys : 54;
        for (int k : {0, 4, 7, 12, 16, 19}) keys.push_back({ch, first + n / 2 - 12 + k});
      }
      const auto capture = [&](int n, const juce::MidiBuffer& first) {
        for (int i = 0; i < n; ++i) {
          r.block(i == 0 ? first : juce::MidiBuffer{});
          for (int c = 0; c < 2; ++c)
            p.out.insert(p.out.end(), r.buf.getReadPointer(c), r.buf.getReadPointer(c) + mpBlock());
        }
      };
      juce::MidiBuffer on, off;
      for (const auto& [c, k] : keys) {
        on.addEvent(juce::MidiMessage::noteOn(c, k, (juce::uint8)100), 0);
        off.addEvent(juce::MidiMessage::noteOff(c, k), 0);
      }
      const int second = static_cast<int>(mpRate() / mpBlock());
      capture(4 * second, on);
      capture(3 * second, off);
      setBake("");
      return p;
    };
    const Pass a = pass("0"), b = pass("0"), c = pass("1");
    const auto rms = [](const std::vector<float>& x) {
      double s = 0.0;
      for (float v : x) s += static_cast<double>(v) * v;
      return x.empty() ? 0.0 : std::sqrt(s / static_cast<double>(x.size()));
    };
    const auto apart = [&](const std::vector<float>& x, const std::vector<float>& y) {
      std::vector<float> d(std::min(x.size(), y.size()));
      for (size_t i = 0; i < d.size(); ++i) d[i] = x[i] - y[i];
      return 20.0 * std::log10(std::max(rms(d), 1e-12) / std::max(rms(x), 1e-12));
    };
    // The level of each octave band from 63 Hz, over the whole render.
    const auto bands = [&](const std::vector<float>& x) {
      constexpr int order = 15, size = 1 << order;
      juce::dsp::FFT fft(order);
      std::vector<double> sum(9, 0.0);
      std::vector<float> w(2 * size);
      const size_t blocksPerHop = static_cast<size_t>(mpBlock()) * 2;
      // Left channel only: frames interleaved block by block.
      std::vector<float> left;
      for (size_t i = 0; i + blocksPerHop <= x.size(); i += blocksPerHop)
        left.insert(left.end(), x.begin() + static_cast<long>(i), x.begin() + static_cast<long>(i) + mpBlock());
      for (size_t at = 0; at + size <= left.size(); at += size / 2) {
        std::fill(w.begin(), w.end(), 0.0f);
        for (int i = 0; i < size; ++i)
          w[static_cast<size_t>(i)] = left[at + static_cast<size_t>(i)] *
                                      static_cast<float>(0.5 - 0.5 * std::cos(2.0 * 3.141592653589793 * i / size));
        fft.performFrequencyOnlyForwardTransform(w.data());
        for (int k = 1; k < size / 2; ++k) {
          const double hz = k * mpRate() / size;
          const int band = static_cast<int>(std::floor(std::log2(hz / 62.5)));
          if (band >= 0 && band < 9) sum[static_cast<size_t>(band)] += static_cast<double>(w[static_cast<size_t>(k)]) * w[static_cast<size_t>(k)];
        }
      }
      return sum;
    };
    const auto la = bands(a.out), lc = bands(c.out);
    std::printf("    shelves: %d of %d retuned samples hold their shelves; with the switch off %d\n", (int)c.shelved,
                (int)c.retuned, (int)a.shelved);
    std::printf("    shelves: level %.1f dBFS; live twice %.1f dB apart; live and in the samples %.1f dB apart\n",
                20.0 * std::log10(std::max(rms(a.out), 1e-12)), apart(a.out, b.out), apart(a.out, c.out));
    double worst = 0.0;
    std::printf("    shelves: octave bands from 63 Hz, in the samples against live (dB):");
    for (size_t i = 0; i < la.size(); ++i) {
      const double d = la[i] > 0.0 && lc[i] > 0.0 ? 10.0 * std::log10(lc[i] / la[i]) : 0.0;
      std::printf(" %+.2f", d);
      worst = std::max(worst, std::fabs(d));
    }
    std::printf("\n");
    MP_CHECK(rms(a.out) > 1e-4, "the chord sounds");
    MP_CHECK(worst < 0.1, "every octave band within 0.1 dB of the voices' own filters");
  }
};
static RealSetShelvesProbe g_realSetShelves;

class RealSetDrawProbe final : public mp::test::Test {
public:
  RealSetDrawProbe() : Test("probe.real-set.draw", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), "loads");
    int n = 0, on = 0;
    for (const auto& s : r.proc.stopList()) {
      if (!s.playable || s.control) continue;
      r.proc.setStopEngaged(s.stopId, true);
      ++n; on += r.proc.stopEngaged(s.stopId) ? 1 : 0;
    }
    r.blocks(200);
    for (const auto& s : r.proc.stopList()) if (s.playable && !s.control) r.proc.setStopEngaged(s.stopId, true);
    r.blocks(20);
    int later = 0;
    for (const auto& s : r.proc.stopList()) later += r.proc.stopEngaged(s.stopId) ? 1 : 0;
    for (const auto& s : r.proc.stopList()) if (r.proc.stopEngaged(s.stopId)) std::printf("    draw: on %s\n", s.name.c_str());
    {
      int nb = 0;
      for (const auto& [id, sw] : r.proc.organModel().switches) {
        const std::string& n = sw.name;
        const bool named = n.find("lower") != std::string::npos || n.find("otore") != std::string::npos;
        if (!named || n.rfind("__", 0) == 0 || n.find("load") != std::string::npos) continue;
        if (sw.clickable || sw.accessibleForInput || sw.dispInstanceId != 0) {
          std::printf("    draw: blower %lld %s engaged %d\n", (long long)id, n.c_str(), r.proc.switchEngaged(id) ? 1 : 0);
          r.proc.setSwitchEngaged(id, true);
          ++nb;
        }
      }
      r.blocks(1200);
      for (const auto& e : r.proc.stopList()) if (!r.proc.stopEngaged(e.stopId)) r.proc.setStopEngaged(e.stopId, true);
      r.blocks(400);
      int on = 0;
      for (const auto& e : r.proc.stopList()) on += r.proc.stopEngaged(e.stopId) ? 1 : 0;
      std::printf("    draw: %d blowers, %d stops on\n", nb, on);
    }
    for (const auto& [kid, kb] : r.proc.organModel().keyboards) {
      r.proc.clearChannelAssignments();
      r.proc.setKeyboardForChannel(1, kid);
      r.blocks(5);
      juce::MidiBuffer m;
      const int note = kb.firstMidiNote + kb.numKeys / 2;
      m.addEvent(juce::MidiMessage::noteOn(1, note, (juce::uint8)100), 0);
      r.block(m);
      r.blocks(40);
      const auto h = r.tonePipes();
      std::printf("    draw: kb %d %s input %d keys %d first %d note %d -> voices %d pallets %d sounding %d\n", (int)kid, kb.name.c_str(), kb.accessibleForInput ? 1 : 0, kb.numKeys, kb.firstMidiNote, note, h.voices, h.pallets, r.proc.soundingVoices());
      juce::MidiBuffer off;
      off.addEvent(juce::MidiMessage::noteOff(1, note), 0);
      r.block(off);
      r.blocks(100);
    }
    std::printf("    draw: %d stops set, %d engaged at once, %d after 20 blocks\n", n, on, later);
  }
};
static RealSetDrawProbe g_realSetDraw;

// Every coupler the organ defines from a keyboard to a division sounds that
// division's pipes (#1272: Friesach's sounded only their key noises).
class RealSetCouplersProbe final : public mp::test::Test {
public:
  RealSetCouplersProbe() : Test("probe.real-set.couplers", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    const auto& m = r.proc.organModel();
    const auto stops = r.proc.stopList();
    int couplers = 0;
    std::string failed;
    for (const auto& ka : m.keyActions) {
      if (ka.conditionSwitchId == 0 || ka.sourceKeyboard == 0 || ka.destIsKeyboard || ka.destDivision == 0) continue;
      int drawnThere = 0;
      for (const auto& s : stops) {
        const bool there = s.divisionId == ka.destDivision && s.playable && !s.control;
        r.proc.setStopEngaged(s.stopId, there);
        if (there) ++drawnThere;
      }
      if (drawnThere == 0) {
        std::printf("  division %d has no stops to sound: its coupler left out\n", ka.destDivision);
        continue;
      }
      ++couplers;
      r.proc.setSwitchEngaged(r.proc.playerSwitchFor(ka.conditionSwitchId), false);
      r.proc.setSwitchEngaged(ka.conditionSwitchId, false);
      r.proc.clearChannelAssignments();
      r.proc.setKeyboardForChannel(1, static_cast<mp::Id>(ka.sourceKeyboard));
      r.blocks(40);
      const int note = ka.numKeys > 0 ? ka.firstSourceNote + ka.numKeys / 2 : 60;
      const auto sw = m.switches.find(ka.conditionSwitchId);
      const std::string name = sw != m.switches.end() ? sw->second.name : std::to_string(ka.conditionSwitchId);
      const auto press = [&](bool coupled) {
        r.proc.setSwitchEngaged(r.proc.playerSwitchFor(ka.conditionSwitchId), coupled);
        r.proc.setSwitchEngaged(ka.conditionSwitchId, coupled);
        r.blocks(20);
        // The last press's release tails die away first, up to 10 s: they are
        // tone voices too.
        for (int i = 0; i < 1900 && r.proc.soundingTonePipes() > 0; ++i) r.block();
        juce::MidiBuffer down;
        down.addEvent(juce::MidiMessage::noteOn(1, note, 0.8f), 0);
        r.block(down);
        r.blocks(40);
        const Rig::Heard heard = r.tonePipes();
        juce::MidiBuffer up;
        up.addEvent(juce::MidiMessage::noteOff(1, note), 0);
        r.block(up);
        r.blocks(200);
        return heard;
      };
      const Rig::Heard off = press(false);
      const Rig::Heard on = press(true);
      press(false);
      // Voices where the set sounds here; pallets where it is silent.
      const bool audible = off.voices > 0 || on.voices > 0;
      const bool couples = audible ? on.voices > off.voices : on.pallets > off.pallets;
      std::printf("  coupler %s (switch %lld), keyboard %d to division %d (%d stops drawn), key %d: "
                  "tone voices %d without, %d with; tone pallets %d, %d%s\n",
                  name.c_str(), static_cast<long long>(ka.conditionSwitchId), ka.sourceKeyboard, ka.destDivision,
                  drawnThere, note, off.voices, on.voices, off.pallets, on.pallets, couples ? "" : "  <-- silent");
      if (!couples) failed += (failed.empty() ? "" : ", ") + name;
    }
    std::printf("  %d couplers to a division\n", couplers);
    MP_CHECK(failed.empty(), "every coupler sounds the pipes of the division it couples; not: " + failed);
  }
};
static RealSetCouplersProbe g_realSetCouplers;

// The switches named in MP_PROBE_SWITCHES (ids, comma separated) and each
// continuous control, after a load and after the load settles: what is on
// before anyone touches the console (#1386).
class RealSetSwitchesProbe final : public mp::test::Test {
public:
  RealSetSwitchesProbe() : Test("probe.real-set.switches", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    const char* ids = std::getenv("MP_PROBE_SWITCHES");
    if (path == nullptr || ids == nullptr) return;
    // A player's settings folder (MP_PROBE_DATA): the organ loads with what
    // they saved, as their program starts it.
    const juce::File before = mp::dataFolder();
    if (const char* d = std::getenv("MP_PROBE_DATA")) mp::setDataFolder(juce::File(juce::String::fromUTF8(d)));
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    const auto& m = r.proc.organModel();
    // "on": every switch engaged, by name.
    const bool allOn = std::strcmp(ids, "on") == 0;
    const auto show = [&](const char* when) {
      if (allOn) {
        for (const auto& [id, sw] : m.switches)
          if (r.proc.switchEngaged(id))
            std::printf("  %s: ON %lld %s\n", when, static_cast<long long>(id), sw.name.c_str());
        for (const auto& [id, st] : m.stops)
          if (r.proc.stopEngaged(id))
            std::printf("  %s: STOP %lld %s\n", when, static_cast<long long>(id), st.name.c_str());
        return;
      }
      for (const auto& part : juce::StringArray::fromTokens(ids, ",", "")) {
        const mp::Id id = part.trim().getLargeIntValue();
        const auto sw = m.switches.find(id);
        std::printf("  %s: switch %lld %s: %s\n", when, static_cast<long long>(id),
                    sw != m.switches.end() ? sw->second.name.c_str() : "?", r.proc.switchEngaged(id) ? "ON" : "off");
      }
      for (const auto& [id, cc] : m.continuousControls)
        std::printf("  %s: control %lld %s = %d\n", when, static_cast<long long>(id), cc.name.c_str(),
                    r.proc.continuousControlValue(id));
    };
    show("loaded");
    r.blocks(200);
    show("settled");
    mp::setDataFolder(before);
  }
};
static RealSetSwitchesProbe g_realSetSwitches;

// The crescendo plays the same registration at a value whichever way the
// shoe came to it (#1274: Düren's stayed on its highest step going back).
class RealSetCrescendoProbe final : public mp::test::Test {
public:
  RealSetCrescendoProbe() : Test("probe.real-set.crescendo", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    const mp::Id cres = r.proc.stageSwitches().crescendoControl();
    if (cres == 0) {
      std::printf("  no crescendo\n");
      return;
    }
    const auto stops = r.proc.stopList();
    const auto drawn = [&] {
      std::set<mp::Id> on;
      for (const auto& s : stops)
        if (r.proc.stopEngaged(s.stopId)) on.insert(s.stopId);
      return on;
    };
    std::vector<std::set<mp::Id>> up(128), down(128);
    r.proc.setControlValue(cres, 0);
    r.blocks(4);
    for (int v = 0; v <= 127; ++v) {
      r.proc.setControlValue(cres, v);
      r.blocks(2);
      up[static_cast<size_t>(v)] = drawn();
    }
    for (int v = 127; v >= 0; --v) {
      r.proc.setControlValue(cres, v);
      r.blocks(2);
      down[static_cast<size_t>(v)] = drawn();
    }
    // Going down, a step may hold until the threshold below it: rows that
    // engage both ways ("this step now": Nancy, Cracow, Alessandria) select
    // the step whose threshold the shoe passes, from above as from below.
    // What must not happen is a registration from further up (#1274).
    int differ = 0, behind = 0, steps = 0;
    for (int v = 0; v <= 127; ++v) {
      const auto at = static_cast<size_t>(v);
      if (v > 0 && up[at] != up[at - 1]) ++steps;
      if (up[at] == down[at]) continue;
      size_t next = at + 1;
      while (next < up.size() && up[next] == up[at]) ++next;
      if (next < up.size() && down[at] == up[next]) {
        ++behind;
        continue;
      }
      ++differ;
      if (differ <= 5)
        std::printf("  at %d: %zu stops drawn on the way up, %zu on the way down\n", v,
                    up[static_cast<size_t>(v)].size(), down[static_cast<size_t>(v)].size());
    }
    std::printf("  crescendo control %lld: %zu stage rows, %d changes of registration on the way up, "
                "%zu stops at the top; going down, %d values a step behind as the rows define\n",
                static_cast<long long>(cres), r.proc.stageSwitches().stepCount(cres), steps, up[127].size(), behind);
    MP_CHECK(differ == 0, "going down, the registration of that value or of the step just above it: " +
                              std::to_string(differ) + " values differ");
    MP_CHECK(down[0] == up[0], "back at the start, the registration it started with");
  }
};
static RealSetCrescendoProbe g_realSetCrescendo;

// Lossless compression on a real set (#1343): each level's memory, load
// time and render time against plain, and the render the same to the bit.
// Every playable stop drawn, a passage on the first manual: eight chords of
// eight keys, each held 250 blocks of 256 frames (1.3 s at 48 kHz), then the
// releases, 2,400 blocks in all. Played three times: the first pass decodes
// every attack, the next two read loops already decoded; the time is the
// first pass and the fastest. Every sample of the first pass is compared.
class RealSetCompressionProbe final : public mp::test::Test {
public:
  RealSetCompressionProbe() : Test("probe.real-set.compression", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    struct Result {
      double loadSeconds = 0, renderSeconds = 0, firstSeconds = 0, cpuSeconds = 0;
      int64_t bytes = 0;
      std::vector<float> out;
    };
    // The width plain samples are held at: 24 bits unless a run asks for
    // another, to see how much of plain's cost is reading memory.
    mp::SampleStorage plainStorage = mp::SampleStorage::Int24;
    const auto measure = [&](bool coded, mp::SplitRiceLevel level, Result& res,
                             mp::LossyLevel lossy = mp::LossyLevel::None) {
      Rig r;
      // A run on packages keeps each setting's samples in a cache, so only
      // the first load reads the archive.
      if (const char* dir = std::getenv("MP_PROBE_CACHE_DIR"); dir != nullptr && *dir != 0) {
        mp::MasterpieceProcessor::setCacheDirectoryForTests(juce::File(juce::String::fromUTF8(dir)));
        r.proc.overrideCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
      } else {
        r.proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
      }
      if (!coded) r.proc.setSampleStorage(plainStorage);
      r.proc.setCodeSamples(coded);
      r.proc.setCodeLevel(level);
      r.proc.setCodeLossy(lossy);
      // Disk streaming, on request: release tails and every sample past a
      // fifth of a second read from disk while they play.
      if (std::getenv("MP_PROBE_STREAM") != nullptr) {
        r.proc.setStreamReleases(true);
        r.proc.setStreamHeadFrames(9600);
      }
      const auto t0 = std::chrono::steady_clock::now();
      if (!r.load(path)) return false;
      res.loadSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      res.bytes = r.proc.sampleLibrary().residentBytes();
      std::printf("    load: %d of %d samples, %d missing, %d failed, %zu resident, stopped at the memory limit %d\n",
                  r.last.samples.loaded, r.last.samples.wanted, r.last.samples.missing, r.last.samples.failed,
                  r.proc.sampleLibrary().residentCount(), r.last.outOfMemory ? 1 : 0);
      for (const auto& s : r.proc.stopList()) r.proc.setStopEngaged(s.stopId, s.playable && !s.control);
      mp::Id first = 0;
      for (const auto& [id, kb] : r.proc.organModel().keyboards) {
        (void)kb;
        if (first == 0 || id < first) first = id;
      }
      r.proc.clearChannelAssignments();
      r.proc.setKeyboardForChannel(1, first);
      r.blocks(40);
      static constexpr int kChord[8] = {36, 43, 48, 55, 60, 64, 67, 72};
      static constexpr int kShift[8] = {0, 5, 7, 2, 9, 4, 11, 3};
      res.out.clear();
      res.renderSeconds = 1e9;
      for (int pass = 0; pass < 3; ++pass) {
        double seconds = 0;
        // Processor time across every thread of the program: the render
        // thread, its workers and the streamer.
        double cpu = 0;
        for (int b = 0; b < 2400; ++b) {
          juce::MidiBuffer events;
          if (b % 250 == 0 && b <= 2000) {
            const int k = b / 250;
            if (k > 0)
              for (const int n : kChord) events.addEvent(juce::MidiMessage::noteOff(1, n + kShift[k - 1]), 0);
            if (k < 8)
              for (const int n : kChord) events.addEvent(juce::MidiMessage::noteOn(1, n + kShift[k], 0.8f), 0);
          }
          const auto s0 = std::chrono::steady_clock::now();
          const std::clock_t c0 = std::clock();
          r.block(events);
          cpu += static_cast<double>(std::clock() - c0) / CLOCKS_PER_SEC;
          seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - s0).count();
          if (pass == 0)
            for (int c = 0; c < 2; ++c) {
              const float* d = r.buf.getReadPointer(c);
              res.out.insert(res.out.end(), d, d + r.buf.getNumSamples());
            }
        }
        if (pass == 0) res.firstSeconds = seconds;
        res.renderSeconds = std::min(res.renderSeconds, seconds);
        res.cpuSeconds = pass == 0 ? cpu : std::min(res.cpuSeconds, cpu);
        const auto& cache = r.proc.voiceEngine().blockCache();
        if (coded)
          std::printf("    pass %d: %.3f s, cache %zu MB: %llu hits, %llu decoded, %llu decoded again;"
                      " %llu blocks decoded in all\n",
                      pass + 1, seconds, cache.bytes() >> 20, static_cast<unsigned long long>(cache.hits()),
                      static_cast<unsigned long long>(cache.fills()), static_cast<unsigned long long>(cache.refaults()),
                      static_cast<unsigned long long>(r.proc.voiceEngine().blocksDecoded()));
      }
      std::printf("    cpu: %.3f s in the fastest pass, every thread; %lld stream underruns\n", res.cpuSeconds,
                  static_cast<long long>(r.proc.streamUnderruns()));
      return true;
    };
    Result plain;
    MP_CHECK(measure(false, mp::SplitRiceLevel::Medium, plain), std::string("the set loads: ") + path);
    std::printf("  plain: %.0f MB, load %.1f s, render %.3f s first, %.3f s fastest, %zu samples\n",
                static_cast<double>(plain.bytes) / 1e6, plain.loadSeconds, plain.firstSeconds, plain.renderSeconds,
                plain.out.size());
    // The plain render to a file, raw floats, for a bit-for-bit check of an
    // engine change against the build before it.
    if (const char* dump = std::getenv("MP_PROBE_DUMP"); dump != nullptr && *dump != 0)
      if (std::FILE* f = std::fopen(dump, "wb")) {
        std::fwrite(plain.out.data(), sizeof(float), plain.out.size(), f);
        std::fclose(f);
      }
    // Plain at other widths: 16 bits reads two bytes a sample, floats four.
    // How the cost follows the width says how much of it is memory.
    if (std::getenv("MP_PROBE_STORAGES") != nullptr) {
      for (const auto storage : {mp::SampleStorage::Int16, mp::SampleStorage::Float32}) {
        plainStorage = storage;
        Result w;
        MP_CHECK(measure(false, mp::SplitRiceLevel::Medium, w), "the set loads at another width");
        std::printf("  plain at %s: %.0f MB, render %.3f s first (%.2fx 24-bit), %.3f s fastest (%.2fx 24-bit)\n",
                    storage == mp::SampleStorage::Int16 ? "16 bits" : "float", static_cast<double>(w.bytes) / 1e6,
                    w.firstSeconds, w.firstSeconds / plain.firstSeconds, w.renderSeconds,
                    w.renderSeconds / plain.renderSeconds);
      }
      plainStorage = mp::SampleStorage::Int24;
      return;
    }
    // Plain again: a set that renders differently each time it loads
    // differs from itself, and no level can match it.
    if (std::getenv("MP_PROBE_PLAIN_TWICE") != nullptr) {
      Result again;
      MP_CHECK(measure(false, mp::SplitRiceLevel::Medium, again), "the set loads again");
      size_t differ = 0;
      for (size_t i = 0; i < std::min(again.out.size(), plain.out.size()); ++i)
        if (std::memcmp(&again.out[i], &plain.out[i], sizeof(float)) != 0) ++differ;
      std::printf("  plain again: %.0f MB, %zu of %zu samples differ\n", static_cast<double>(again.bytes) / 1e6,
                  differ, again.out.size());
    }
    // Every level is measured before any is judged: one that differs from
    // plain still leaves the others' figures.
    std::string differs;
    for (const auto level : {mp::SplitRiceLevel::UltraLight, mp::SplitRiceLevel::Light,
                             mp::SplitRiceLevel::Medium}) {
      // The lane codec left out on request: the comparison with 0.10 is of
      // the two codecs both have.
      if (level == mp::SplitRiceLevel::UltraLight && std::getenv("MP_PROBE_NO_LANES") != nullptr) continue;
      // One level only, by name, for a profile of its decoding.
      if (const char* only = std::getenv("MP_PROBE_LEVEL");
          only != nullptr && *only != 0 && std::string(only) != mp::splitRiceLevelName(level))
        continue;
      Result res;
      MP_CHECK(measure(true, level, res), "the set loads coded");
      size_t differ = 0;
      float worst = 0;
      for (size_t i = 0; i < std::min(res.out.size(), plain.out.size()); ++i)
        if (std::memcmp(&res.out[i], &plain.out[i], sizeof(float)) != 0) {
          ++differ;
          worst = std::max(worst, std::abs(res.out[i] - plain.out[i]));
        }
      std::printf("  %s: %.0f MB (%.2fx smaller), load %.1f s, render %.3f s first (%.2fx plain), %.3f s fastest"
                  " (%.2fx plain); %zu of %zu samples differ, at most %g\n",
                  mp::splitRiceLevelName(level), static_cast<double>(res.bytes) / 1e6,
                  static_cast<double>(plain.bytes) / static_cast<double>(std::max<int64_t>(res.bytes, 1)),
                  res.loadSeconds, res.firstSeconds, res.firstSeconds / plain.firstSeconds, res.renderSeconds,
                  res.renderSeconds / plain.renderSeconds, differ, res.out.size(), static_cast<double>(worst));
      if (res.out.size() != plain.out.size() || differ != 0)
        differs += std::string(differs.empty() ? "" : ", ") + mp::splitRiceLevelName(level);
    }
    // The two lossy levels on request: their size and time beside the lossless
    // ones, and how far below the sound their error lies.
    if (std::getenv("MP_PROBE_LOSSY") != nullptr)
      for (const auto lossy : {mp::LossyLevel::Light, mp::LossyLevel::Max}) {
        Result res;
        MP_CHECK(measure(true, mp::kLossyCodecLevel, res, lossy), "the set loads at a lossy level");
        double signal = 0, noise = 0;
        for (size_t i = 0; i < std::min(res.out.size(), plain.out.size()); ++i) {
          const double e = static_cast<double>(res.out[i]) - plain.out[i];
          signal += static_cast<double>(plain.out[i]) * plain.out[i];
          noise += e * e;
        }
        std::printf("  %s: %.0f MB (%.2fx smaller), load %.1f s, render %.3f s first (%.2fx plain), %.3f s fastest"
                    " (%.2fx plain), cpu %.3f s (%.2fx plain); error %.1f dB below the sound\n",
                    mp::lossyLevelName(lossy), static_cast<double>(res.bytes) / 1e6,
                    static_cast<double>(plain.bytes) / static_cast<double>(std::max<int64_t>(res.bytes, 1)),
                    res.loadSeconds, res.firstSeconds, res.firstSeconds / plain.firstSeconds, res.renderSeconds,
                    res.renderSeconds / plain.renderSeconds, res.cpuSeconds, res.cpuSeconds / plain.cpuSeconds,
                    noise > 0 ? 10.0 * std::log10(signal / noise) : 999.0);
      }
    MP_CHECK(differs.empty(), "every level renders what plain renders, to the bit; differ: " + differs);
  }
};
static RealSetCompressionProbe g_realSetCompression;

// The lossy levels on a real set (#1477): for None, Light and Max, the cache
// built from the files and its size, the load from it, the memory, the bits
// removed per sample, and the render against None's. Each level in a cache
// folder of its own under MP_PROBE_CACHE_DIR (or the temporary folder).
class RealSetLossyProbe final : public mp::test::Test {
public:
  RealSetLossyProbe() : Test("probe.real-set.lossy", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    juce::File base = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_lossy_probe");
    if (const char* dir = std::getenv("MP_PROBE_CACHE_DIR"); dir != nullptr && *dir != 0)
      base = juce::File(juce::String::fromUTF8(dir));
    std::vector<float> reference;
    // A package: opened once, and its first definition loaded each time.
    juce::File odf(juce::String::fromUTF8(path));
    if (odf.hasFileExtension(".rar;.zip;.orgue")) {
      Rig opener;
      juce::String error;
      const auto definitions = opener.proc.openPackagedOrgan(odf, error);
      MP_CHECK(!definitions.isEmpty(), "the package opens: " + error.toStdString());
      odf = definitions[0];
    }
    for (const auto lossy : {mp::LossyLevel::None, mp::LossyLevel::Light, mp::LossyLevel::Max}) {
      const auto dir = base.getChildFile(mp::lossyLevelName(lossy));
      dir.deleteRecursively();
      dir.createDirectory();
      mp::MasterpieceProcessor::setCacheDirectoryForTests(dir);
      double seconds[2] = {};
      int64_t cacheBytes = 0, resident = 0;
      double removed = 0, frames = 0;
      std::vector<float> out;
      for (int pass = 0; pass < 2; ++pass) {
        Rig r;
        r.proc.overrideCacheMode(mp::SampleLibrary::CacheMode::PerOrgan);
        r.proc.setCodeSamples(true);
        r.proc.setCodeLevel(mp::presetLevel(lossy == mp::LossyLevel::None ? mp::CompressPreset::Maximum
                                            : lossy == mp::LossyLevel::Light ? mp::CompressPreset::LossyLight
                                                                             : mp::CompressPreset::LossyMax));
        r.proc.setCodeLossy(lossy);
        const auto t0 = std::chrono::steady_clock::now();
        r.proc.prepareToPlay(48000.0, 256);
        const auto last = r.proc.loadOrgan(odf, 0, false);
        r.proc.finishLoadingSamples();  // the probe plays faster than the clock
        seconds[pass] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        MP_CHECK(last.ok, std::string("the set loads: ") + path);
        while (r.proc.cacheWriting()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (pass == 1) continue;
        const auto& lib = r.proc.sampleLibrary();
        resident = static_cast<int64_t>(lib.residentBytes());
        auto of = lib.provider();
        for (const auto& [id, ref] : r.proc.organModel().samples) {
          (void)ref;
          const mp::SampleBuffer* b = of(id);
          if (b == nullptr || b->coded == nullptr) continue;
          const auto& c = *b->coded;
          frames += static_cast<double>(c.numFrames) * c.channels;
          for (size_t i = 0; i < c.shifts.size(); ++i) {
            const uint64_t first = i * mp::kSplitRiceShiftFrames;
            removed += static_cast<double>(c.shifts[i]) * c.channels *
                       static_cast<double>(std::min<uint64_t>(mp::kSplitRiceShiftFrames, c.numFrames - first));
          }
        }
        for (const auto& s : r.proc.stopList()) r.proc.setStopEngaged(s.stopId, s.playable && !s.control);
        mp::Id first = 0;
        for (const auto& [id, kb] : r.proc.organModel().keyboards) {
          (void)kb;
          if (first == 0 || id < first) first = id;
        }
        r.proc.clearChannelAssignments();
        r.proc.setKeyboardForChannel(1, first);
        r.blocks(1240);
        static constexpr int kChord[4] = {36, 48, 55, 64};
        for (int b = 0; b < 1200; ++b) {
          juce::MidiBuffer events;
          if (b == 0)
            for (const int n : kChord) events.addEvent(juce::MidiMessage::noteOn(1, n, 0.8f), 0);
          if (b == 500)
            for (const int n : kChord) events.addEvent(juce::MidiMessage::noteOff(1, n), 0);
          r.block(events);
          for (int ch = 0; ch < 2; ++ch) {
            const float* d = r.buf.getReadPointer(ch);
            out.insert(out.end(), d, d + r.buf.getNumSamples());
          }
        }
      }
      juce::Array<juce::File> files;
      dir.findChildFiles(files, juce::File::findFiles, true);
      for (const auto& f : files) cacheBytes += f.getSize();
      double signal = 0, noise = 0;
      if (lossy == mp::LossyLevel::None) reference = out;
      for (size_t i = 0; i < std::min(out.size(), reference.size()); ++i) {
        signal += static_cast<double>(reference[i]) * reference[i];
        const double e = static_cast<double>(out[i]) - reference[i];
        noise += e * e;
      }
      std::printf("  %s: cache %.1f MB, resident %.1f MB, load from the files %.1f s (cache written), from the "
                  "cache %.1f s, %.2f bits removed per sample, render SNR against None %.1f dB\n",
                  mp::lossyLevelName(lossy), static_cast<double>(cacheBytes) / 1e6, static_cast<double>(resident) / 1e6,
                  seconds[0], seconds[1], frames > 0 ? removed / frames : 0.0,
                  noise > 0 ? 10.0 * std::log10(signal / noise) : 999.0);
      dir.deleteRecursively();
    }
  }
};
static RealSetLossyProbe g_realSetLossy;
// Couplers drawn before the crescendo are still drawn after it has been to
// the top and back to 0 (#1356: Alessandria lost II 8 I, III 8 I, I 8 Ped).
class RealSetCrescendoCouplersProbe final : public mp::test::Test {
public:
  RealSetCrescendoCouplersProbe() : Test("probe.real-set.crescendo-keeps-couplers", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    // The organ's crescendo, or the player's on an organ with none (#1332),
    // its steps filled as a new player's are.
    mp::Id cres = r.proc.stageSwitches().crescendoControl();
    if (cres == 0) {
      r.proc.fillCrescendoSteps();
      cres = r.proc.playerCrescendoControl();
      std::printf("  the player's crescendo\n");
    }
    if (cres == 0) {
      std::printf("  no crescendo\n");
      return;
    }
    // The console's coupler knobs: "II 8 I", "Coupler: I 8 Ped", "55. II 8 I".
    std::vector<std::pair<mp::Id, std::string>> couplers;
    for (const auto& [id, sw] : r.proc.organModel().switches) {
      const std::string& n = sw.name;
      if (n.rfind("__", 0) == 0 || n.find("Piston") != std::string::npos) continue;
      const auto at = n.find_first_of("I");
      if (at == std::string::npos) continue;
      const std::string tail = n.substr(at);
      const bool coupler = (tail.find(" 16 ") != std::string::npos || tail.find(" 8 ") != std::string::npos ||
                            tail.find(" 4 ") != std::string::npos) &&
                           tail.find_first_not_of("IV816 4Pedl") == std::string::npos;
      if (coupler) couplers.emplace_back(id, n);
    }
    r.proc.setControlValue(cres, 0);
    r.blocks(4);
    for (const auto& c : couplers) r.proc.setSwitchEngaged(c.first, true);
    r.blocks(4);
    std::set<mp::Id> seenOff;
    for (int v = 0; v <= 127; v += 4) {
      r.proc.setControlValue(cres, v);
      r.blocks(2);
      for (const auto& c : couplers)
        if (!r.proc.switchEngaged(c.first) && seenOff.insert(c.first).second)
          std::printf("  off on the way up, at %d: %s\n", v, c.second.c_str());
    }
    for (int v = 127; v >= 0; v -= 4) {
      r.proc.setControlValue(cres, v);
      r.blocks(2);
    }
    r.proc.setControlValue(cres, 0);
    r.blocks(4);
    int lost = 0;
    for (const auto& c : couplers)
      if (!r.proc.switchEngaged(c.first)) {
        ++lost;
        std::printf("  off after the crescendo: %s\n", c.second.c_str());
      }
    std::printf("  %zu couplers drawn, %d off after the crescendo went to the top and back\n", couplers.size(), lost);
    MP_CHECK(lost == 0, "every coupler drawn before the crescendo still drawn after it");
  }
};
static RealSetCrescendoCouplersProbe g_realSetCrescendoCouplers;

// The blowers a player started stay running through General Cancel, a
// general stored and recalled and the crescendo (#1218: on Alessandria the
// first press of a combination stopped the blower, twice now).
class RealSetBlowerProbe final : public mp::test::Test {
public:
  RealSetBlowerProbe() : Test("probe.real-set.blower-through-combinations", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    const auto& m = r.proc.organModel();
    // The blower switches a player can work: "Motore (Main Blower)",
    // "Motore Tuba", "Blower".
    std::vector<std::pair<mp::Id, std::string>> blowers;
    for (const auto& [id, sw] : m.switches) {
      const std::string& n = sw.name;
      const bool named = n.find("lower") != std::string::npos || n.find("otore") != std::string::npos;
      if (!named || n.rfind("__", 0) == 0 || n.find("load") != std::string::npos) continue;
      if (sw.clickable || sw.accessibleForInput || sw.dispInstanceId != 0) blowers.emplace_back(id, n);
    }
    if (blowers.empty()) {
      std::printf("  no blower a player can work\n");
      return;
    }
    // What a general holds, as a record of the set.
    for (const auto& e : r.proc.playerCombinations().elements())
      std::printf("  registration: %s %lld %s\n", e.kind == mp::PlayerCombinations::ElementKind::Stop ? "stop" : "switch",
                  static_cast<long long>(e.id), e.name.c_str());
    // Started by hand, as with "Start blower on organ load" off.
    for (const auto& b : blowers) r.proc.setSwitchEngaged(b.first, false);
    r.blocks(200);
    for (const auto& b : blowers) r.proc.setSwitchEngaged(b.first, true);
    r.blocks(400);
    // And the organ's own settings: hidden switches on from load that nothing
    // drives, Alessandria's "NoiseSwitch" that keeps its Tuba division open.
    std::unordered_set<mp::Id> driven;
    for (const auto& l : m.switchLinkages)
      if (l.sourceSwitchId != l.destSwitchId) driven.insert(l.destSwitchId);
    for (const auto& st : m.controlStageSwitches) driven.insert(st.controlledSwitchId);
    for (const auto& [id, sw] : m.switches)
      if (sw.defaultEngaged && driven.count(id) == 0 && !sw.clickable && !sw.accessibleForInput &&
          sw.dispInstanceId == 0 && r.proc.switchEngaged(id))
        blowers.emplace_back(id, sw.name);
    std::string stopped;
    const auto check = [&](const char* step) {
      r.blocks(100);
      for (const auto& b : blowers)
        if (!r.proc.switchEngaged(b.first)) {
          std::printf("  %s stopped %s\n", step, b.second.c_str());
          stopped += std::string(stopped.empty() ? "" : "; ") + step + ": " + b.second;
          r.proc.setSwitchEngaged(b.first, true);
          r.blocks(100);
        }
    };
    check("starting by hand");
    r.proc.pressGeneralCancel();
    check("General Cancel");
    // A general of a few stops, stored and recalled.
    const auto stops = r.proc.stopList();
    int drawn = 0;
    const auto registered = registrationStops(r.proc);
    for (const auto& s : stops)
      if (s.playable && registered.count(s.stopId) != 0 && drawn < 4) {
        r.proc.setStopEngaged(s.stopId, true);
        ++drawn;
      }
    r.blocks(20);
    r.proc.setCaptureMode(true);
    r.proc.pressGeneral(1);
    r.proc.setCaptureMode(false);
    check("storing general 1");
    r.proc.pressGeneralCancel();
    check("General Cancel after the store");
    r.proc.pressGeneral(1);
    check("general 1");
    r.proc.pressGeneral(1);
    check("general 1 again");
    std::printf("  %zu blowers and settings of the organ, checked after each step\n", blowers.size());
    MP_CHECK(stopped.empty(), "every blower started by hand and every setting of the organ still on; off: " + stopped);
  }
};
static RealSetBlowerProbe g_realSetBlower;

// Every Tuba a player draws sounds from some keyboard, its blower running
// (#1240: Alessandria's lit on every division and sounded on none, twice now).
// A stop drawn on two panels (GrandOrgue's console and a jamb): the second
// drawing is a mirror switch wired both ways (#570). A click on either, as
// the console makes it, draws the stop and both knobs, and stays (#1438:
// Alessandria's GrandOrgue console knobs lit without sound, its jamb's knobs
// flashed on and off).
// What chooses among the stops of a real set, and which of it a registration
// holds (#1805); and the latching knobs a registration leaves out.
//   MP_PROBE_ODFS=<a file with one definition a line> mp_tests --only probe.selectors
class SelectorsProbe final : public mp::test::Test {
public:
  SelectorsProbe() : Test("probe.selectors", Category::Functional) {}
  void run() override {
    const char* list = std::getenv("MP_PROBE_ODFS");
    if (list == nullptr) return;
    juce::StringArray files;
    juce::File(juce::String::fromUTF8(list)).readLines(files);
    for (const auto& f : files) {
      if (f.trim().isEmpty()) continue;
      mp::MasterpieceProcessor proc;
      const auto loaded = proc.loadOrgan(juce::File(f.trim()), 0, true);
      const auto& m = proc.organModel();
      std::printf("\n== %s %s stops %zu\n", f.trim().toRawUTF8(), loaded.ok ? "" : "NOT LOADED", m.stops.size());
      std::unordered_set<mp::Id> held;
      for (const auto& e : proc.playerCombinations().elements())
        if (e.kind == mp::PlayerCombinations::ElementKind::Switch) held.insert(e.id);
      const auto found = mp::PlayerCombinations::selectors(m, [&](mp::Id s) { return proc.midiSwitchFor(s); });
      for (const auto& s : found)
        std::printf("  %lld '%s' stops %d%s%s%s  e.g. '%s'\n", static_cast<long long>(s.switchId),
                    m.switches.at(s.switchId).name.c_str(), s.stops, s.both ? " both" : "", s.stored ? " stored" : "",
                    held.count(s.switchId) != 0 ? " held" : "", m.stops.at(s.stopId).name.c_str());
      std::fflush(stdout);
    }
  }
};
static SelectorsProbe g_selectorsProbe;

class RealSetMirrorStopsProbe final : public mp::test::Test {
public:
  RealSetMirrorStopsProbe() : Test("probe.real-set.mirror-stops", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    const auto& m = r.proc.organModel();
    // The switches a stop is drawn by.
    std::unordered_set<mp::Id> stopSwitches;
    for (const auto& [sid, stop] : m.stops)
      if (stop.controllingSwitchId != 0) stopSwitches.insert(stop.controllingSwitchId);
    const std::string tag = "__mirror of ";
    int checked = 0, failed = 0, mirrors = 0, locked = 0;
    auto click = [&](mp::Id id) {
      if (const auto* why = r.proc.unavailableFor(id); why != nullptr && why->noPipes && !r.proc.shownSwitchEngaged(id))
        return false;
      r.proc.setSwitchEngaged(id, !r.proc.shownSwitchEngaged(id));
      r.blocks(8);
      return true;
    };
    for (const auto& [mid, sw] : m.switches) {
      if (sw.name.rfind(tag, 0) != 0) continue;
      const mp::Id orig = std::atoll(sw.name.c_str() + tag.size());
      ++mirrors;
      // Every latching switch drawn twice: a stop's knob, a coupler's, a
      // tremulant's. Pistons spring back and are not compared.
      if (m.switches.count(orig) == 0 || !m.switches.at(orig).latching || !sw.latching) continue;
      // A stop the set has no pipes for refuses the click on every drawing
      // by design (#53); the stop list's probe skips it too.
      if (const auto* why = r.proc.unavailableFor(orig); why != nullptr && why->noPipes) {
        ++locked;
        continue;
      }
      ++checked;
      const auto name = m.switches.count(orig) ? m.switches.at(orig).name : std::to_string(orig);
      r.proc.setSwitchEngaged(orig, false);
      r.blocks(8);
      std::string bad;
      if (!click(mid)) bad += " the mirror's click is refused;";
      else if (!r.proc.shownSwitchEngaged(orig) || !r.proc.shownSwitchEngaged(mid))
        bad += " a click on the mirror leaves the stop " + std::string(r.proc.shownSwitchEngaged(orig) ? "on" : "off") +
               " and the mirror " + (r.proc.shownSwitchEngaged(mid) ? "on" : "off") + ";";
      r.proc.setSwitchEngaged(orig, false);
      r.blocks(8);
      if (!click(orig)) bad += " the stop's click is refused;";
      else if (!r.proc.shownSwitchEngaged(orig) || !r.proc.shownSwitchEngaged(mid))
        bad += " a click on the stop leaves it " + std::string(r.proc.shownSwitchEngaged(orig) ? "on" : "off") +
               " and the mirror " + (r.proc.shownSwitchEngaged(mid) ? "on" : "off") + ";";
      r.proc.setSwitchEngaged(orig, false);
      r.blocks(8);
      if (!bad.empty()) {
        ++failed;
        if (failed <= 12) std::printf("    %s (%lld, mirror %lld):%s\n", name.c_str(), static_cast<long long>(orig),
                                      static_cast<long long>(mid), bad.c_str());
      }
    }
    std::printf("  mirror-stops: %d mirrors, %d latching checked, %d locked, %d wrong, %zu stops\n", mirrors, checked,
                locked, failed, stopSwitches.size());
    MP_CHECK(failed == 0, std::to_string(failed) + " of " + std::to_string(checked) + " mirrored stops do not follow a click");
  }
};
static RealSetMirrorStopsProbe g_realSetMirrorStops;

// The stop list's click (#1438: on Alessandria a stop clicked in the list
// flashed on and off, and only a second click drew it; stops lit at load
// sounded nothing). Each playable stop, clicked as the list clicks it, is
// drawn and stays drawn; a stop shown drawn at load is drawn.
class RealSetStopListClicksProbe final : public mp::test::Test {
public:
  RealSetStopListClicksProbe() : Test("probe.real-set.stop-list-clicks", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    const auto& m = r.proc.organModel();
    const auto list = r.proc.stopList();
    int litAtLoad = 0, litSilent = 0;
    for (const auto& e : list) {
      const auto it = m.stops.find(e.stopId);
      const mp::Id sw = it != m.stops.end() ? it->second.controllingSwitchId : 0;
      const bool shownSw = sw != 0 && r.proc.shownSwitchEngaged(sw);
      if (r.proc.shownStopEngaged(e.stopId) || shownSw) ++litAtLoad;
      if (shownSw != r.proc.stopEngaged(e.stopId)) {
        if (++litSilent <= 8)
          std::printf("    at load %s: switch %s, stop %s\n", e.name.c_str(), shownSw ? "on" : "off",
                      r.proc.stopEngaged(e.stopId) ? "drawn" : "not drawn");
      }
    }
    int checked = 0, flashed = 0, locked = 0, waiting = 0;
    for (const auto& e : list) {
      if (e.control) continue;
      if (!e.playable || r.proc.stopLocked(e.stopId)) {
        ++locked;
        continue;
      }
      // A set with a stop action delay draws its stops a second or two after
      // the click (Sherborne's relays ride a ramp): wait for it, up to about
      // 4 s, MP_PROBE_SETTLE blocks.
      static const int settle = std::getenv("MP_PROBE_SETTLE") ? std::atoi(std::getenv("MP_PROBE_SETTLE")) : 800;
      ++checked;
      r.proc.setStopEngaged(e.stopId, false);
      r.blocks(8);
      r.proc.setStopEngaged(e.stopId, true);
      r.blocks(8);
      for (int b = 8; b < settle && !(r.proc.stopEngaged(e.stopId) && r.proc.shownStopEngaged(e.stopId)); ++b) r.block();
      // A stop its call keeps silent is drawn, as its knob is, and a second
      // click in the list leaves it silent.
      const bool speaks = r.proc.stopEngaged(e.stopId), shown = r.proc.shownStopOut(e.stopId);
      r.proc.setStopEngaged(e.stopId, true);
      r.blocks(8);
      const bool second = r.proc.stopEngaged(e.stopId);
      const bool wrong = !shown || second != speaks;
      if (shown && !speaks) ++waiting;
      if (wrong && flashed < 4) {
        // Which switches the click moved, and where they stand now.
        const auto st = m.stops.find(e.stopId);
        const mp::Id ctl = st != m.stops.end() ? st->second.controllingSwitchId : 0;
        const mp::Id ps = ctl != 0 ? r.proc.playerSwitchFor(ctl) : 0;
        const mp::Id knob = r.proc.stopKnobFor(e.stopId);
        auto nm = [&](mp::Id id) {
          const auto it = m.switches.find(id);
          return it == m.switches.end() ? std::string("-")
                                         : it->second.name + (it->second.latching ? " latching" : " momentary");
        };
        std::printf("      switch %lld (%s) %s; player %lld (%s) %s; knob %lld (%s) %s\n", (long long)ctl,
                    nm(ctl).c_str(), r.proc.switchEngaged(ctl) ? "on" : "off", (long long)ps, nm(ps).c_str(),
                    r.proc.switchEngaged(ps) ? "on" : "off", (long long)knob, nm(knob).c_str(),
                    r.proc.switchEngaged(knob) ? "on" : "off");
        for (const auto& l : m.switchLinkages)
          if (l.sourceSwitchId == ctl || l.destSwitchId == ctl || l.sourceSwitchId == ps || l.destSwitchId == ps)
            std::printf("        link %lld -> %lld (%d/%d, cond %lld) %s -> %s\n", (long long)l.sourceSwitchId,
                        (long long)l.destSwitchId, l.engageAction, l.disengageAction, (long long)l.conditionSwitchId,
                        nm(l.sourceSwitchId).c_str(), nm(l.destSwitchId).c_str());
      }
      if (wrong && ++flashed <= 12)
        std::printf("    %s (%lld): one click leaves it %s, shown %s; a second click %s\n", e.name.c_str(),
                    static_cast<long long>(e.stopId), speaks ? "speaking" : "silent", shown ? "on" : "off",
                    second ? "makes it speak" : "does not either");
      r.proc.setStopEngaged(e.stopId, false);
      r.blocks(8);
    }
    std::printf("  stop-list-clicks: %zu stops, %d lit at load, %d lit but not drawn, %d checked, %d locked, %d waiting for a call, %d wrong\n",
                list.size(), litAtLoad, litSilent, checked, locked, waiting, flashed);
    MP_CHECK(litSilent == 0, std::to_string(litSilent) + " stops show drawn at load and are not");
    MP_CHECK(flashed == 0, std::to_string(flashed) + " of " + std::to_string(checked) + " stops do not stay drawn on a click");
  }
};
static RealSetStopListClicksProbe g_realSetStopListClicks;

class RealSetTubaProbe final : public mp::test::Test {
public:
  RealSetTubaProbe() : Test("probe.real-set.tuba-sounds", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    const auto& m = r.proc.organModel();
    for (const auto& [id, sw] : m.switches)
      if ((sw.name.find("lower") != std::string::npos || sw.name.find("otore") != std::string::npos) &&
          sw.name.find("load") == std::string::npos && (sw.clickable || sw.accessibleForInput))
        r.proc.setSwitchEngaged(id, true);
    r.blocks(600);
    // The knobs a player draws: a Tuba stop's, or a switch named Tuba that
    // reaches a Tuba division (Alessandria's four, one a keyboard, into a
    // division whose one stop the organ keeps drawn).
    const auto stops = r.proc.stopList();
    std::vector<std::pair<mp::Id, std::string>> knobs;
    for (const auto& [id, sw] : m.switches)
      if (sw.name.find("Tuba") != std::string::npos && sw.name.rfind("__", 0) != 0 &&
          sw.name.find("lower") == std::string::npos && sw.name.find("load") == std::string::npos &&
          (sw.clickable || sw.dispInstanceId != 0))
        knobs.emplace_back(id, sw.name);
    std::sort(knobs.begin(), knobs.end());
    const auto heard = [&] {
      Rig::Heard best;
      for (const auto& [kid, kb] : m.keyboards) {
        r.proc.clearChannelAssignments();
        r.proc.setKeyboardForChannel(1, kid);
        r.blocks(10);
        juce::MidiBuffer down;
        down.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
        r.block(down);
        r.blocks(40);
        const Rig::Heard h = r.tonePipes();
        // The pipes it opens, and the wind they get: a pallet open on an
        // empty windchest sounds nothing.
        if (h.pallets > 0 && best.pallets == 0)
          for (const auto& [rankId, rank] : m.ranks) {
            if (rank.isNoise || rank.noiseEffect) continue;
            for (const auto& pipe : rank.pipes)
              if (pipe.palletSwitchId != 0 && r.proc.switchEngaged(pipe.palletSwitchId)) {
                const mp::Id c = r.proc.wind().compartmentForPipe(pipe);
                std::printf("    keyboard %lld opens %s, wind %lld at %.2f of %.2f\n", static_cast<long long>(kid),
                            rank.name.c_str(), static_cast<long long>(c), r.proc.wind().pressureFor(c),
                            r.proc.wind().nominalFor(c));
                break;
              }
          }
        juce::MidiBuffer up;
        up.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        r.block(up);
        r.blocks(100);
        best.voices = std::max(best.voices, h.voices);
        best.pallets = std::max(best.pallets, h.pallets);
      }
      return best;
    };
    const auto registered = registrationStops(r.proc);
    // A Tuba stop the organ keeps drawn (DefaultToEngaged) stays so: its
    // couplers play it.
    std::set<mp::Id> kept;
    for (const auto& k : knobs)
      if (r.proc.switchEngaged(k.first)) kept.insert(k.first);
    const auto allIn = [&] {
      for (const auto& s : stops)
        if (registered.count(s.stopId) != 0) r.proc.setStopEngaged(s.stopId, false);
      for (const auto& k : knobs) r.proc.setSwitchEngaged(k.first, kept.count(k.first) != 0);
    };
    // What a plain stop sounds, to know what this machine can hear of it.
    for (const auto& s : stops)
      if (s.playable && registered.count(s.stopId) != 0) {
        allIn();
        r.proc.setStopEngaged(s.stopId, true);
        r.blocks(40);
        const Rig::Heard h = heard();
        std::printf("  for reference, %s: tone voices %d, tone pallets %d\n", s.name.c_str(), h.voices, h.pallets);
        break;
      }
    std::string silent;
    int tubas = 0;
    for (const auto& [knob, name] : knobs) {
      ++tubas;
      allIn();
      r.proc.setSwitchEngaged(knob, true);
      r.blocks(40);
      const Rig::Heard best = heard();
      std::printf("  %s: tone voices %d, tone pallets %d\n", name.c_str(), best.voices, best.pallets);
      if (best.voices == 0 && best.pallets == 0) silent += (silent.empty() ? "" : ", ") + name;
    }
    if (tubas == 0) std::printf("  no Tuba\n");
    MP_CHECK(silent.empty(), "every Tuba drawn sounds from a keyboard; silent: " + silent);
  }
};
static RealSetTubaProbe g_realSetTuba;

// Every stop drawn alone, played from every keyboard: the voices and pallets
// it sounds, and the wind its first open pipe gets. A division silent while
// the others sound shows as a row of zeros (#1535).
class RealSetEveryStopProbe final : public mp::test::Test {
public:
  RealSetEveryStopProbe() : Test("probe.real-set.every-stop", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    const auto& m = r.proc.organModel();
    for (const auto& [id, sw] : m.switches)
      if ((sw.name.find("lower") != std::string::npos || sw.name.find("otore") != std::string::npos) &&
          sw.name.find("load") == std::string::npos && (sw.clickable || sw.accessibleForInput))
        r.proc.setSwitchEngaged(id, true);
    r.blocks(600);
    const auto stops = r.proc.stopList();
    const auto registered = registrationStops(r.proc);
    std::string silent;
    // MP_PROBE_SWITCHES="a,b,c": their states, then each engaged in turn and
    // the states again.
    if (const char* ids = std::getenv("MP_PROBE_SWITCHES")) {
      std::vector<mp::Id> list;
      for (const auto& t : juce::StringArray::fromTokens(ids, ",", "")) list.push_back(t.getLargeIntValue());
      const auto show = [&](const char* when) {
        std::printf("    %s:", when);
        for (mp::Id id : list) std::printf(" %lld=%d", static_cast<long long>(id), r.proc.switchEngaged(id) ? 1 : 0);
        std::printf("\n");
      };
      show("after load");
      for (mp::Id id : list) {
        r.proc.setSwitchEngaged(id, !r.proc.switchEngaged(id));
        r.blocks(40);
        char what[64];
        std::snprintf(what, sizeof what, "after flipping %lld", static_cast<long long>(id));
        show(what);
      }
      return;
    }
    for (const auto& s : stops) {
      if (!s.playable || registered.count(s.stopId) == 0) continue;
      for (const auto& o : stops)
        if (registered.count(o.stopId) != 0) r.proc.setStopEngaged(o.stopId, false);
      r.proc.setStopEngaged(s.stopId, true);
      r.blocks(40);
      int bestVoices = 0, bestPallets = 0;
      std::string where;
      for (const auto& [kid, kb] : m.keyboards) {
        r.proc.clearChannelAssignments();
        r.proc.setKeyboardForChannel(1, kid);
        r.blocks(10);
        juce::MidiBuffer down;
        down.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
        r.block(down);
        r.blocks(40);
        const Rig::Heard h = r.tonePipes();
        if (std::getenv("MP_PROBE_VERBOSE") != nullptr) {
          int inputs = 0;
          for (const auto& in : m.divisionInputs)
            if (r.proc.switchEngaged(in.switchId)) ++inputs;
          int keysOn = 0;
          for (const auto& [ksw, key] : m.keyboardKeys)
            if (static_cast<mp::Id>(key.keyboardId) == kid && r.proc.switchEngaged(ksw)) ++keysOn;
          const auto stIt = m.stops.find(s.stopId);
          if (const auto rk = m.ranks.find(stIt == m.stops.end() ? 0 : stIt->second.hintPrimaryRankId); rk != m.ranks.end() && !rk->second.pipes.empty()) {
            const auto& pipe = rk->second.pipes[rk->second.pipes.size() / 2];
            const mp::Id c = r.proc.wind().compartmentForPipe(pipe);
            std::printf("    rank %s: wind %lld at %.3f of %.3f, source %lld\n", rk->second.name.c_str(),
                        static_cast<long long>(c), r.proc.wind().pressureFor(c), r.proc.wind().nominalFor(c),
                        static_cast<long long>(pipe.windSourceCompartmentId));
          }
          std::printf("    keys on %d of keyboard %lld\n", keysOn, static_cast<long long>(kid));
          const auto st = m.stops.find(s.stopId);
          const mp::Id ctl = st == m.stops.end() ? 0 : st->second.controllingSwitchId;
          std::printf("    keyboard %lld: inputs on %d, stop switch %lld %s, voices %d\n", static_cast<long long>(kid),
                      inputs, static_cast<long long>(ctl), ctl != 0 && r.proc.switchEngaged(ctl) ? "on" : "off", h.voices);
        }
        if (h.pallets > 0 && where.empty())
          for (const auto& [rankId, rank] : m.ranks) {
            if (rank.isNoise || rank.noiseEffect) continue;
            for (const auto& pipe : rank.pipes)
              if (pipe.palletSwitchId != 0 && r.proc.switchEngaged(pipe.palletSwitchId)) {
                const mp::Id c = r.proc.wind().compartmentForPipe(pipe);
                char buf[200];
                std::snprintf(buf, sizeof buf, " from keyboard %lld, %s, wind %lld at %.2f of %.2f",
                              static_cast<long long>(kid), rank.name.c_str(), static_cast<long long>(c),
                              r.proc.wind().pressureFor(c), r.proc.wind().nominalFor(c));
                where = buf;
                break;
              }
            if (!where.empty()) break;
          }
        juce::MidiBuffer up;
        up.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        r.block(up);
        r.blocks(100);
        bestVoices = std::max(bestVoices, h.voices);
        bestPallets = std::max(bestPallets, h.pallets);
      }
      std::printf("  %-32s voices %3d pallets %3d%s\n", s.name.c_str(), bestVoices, bestPallets, where.c_str());
      if (bestVoices == 0) silent += (silent.empty() ? "" : ", ") + s.name;
    }
    MP_CHECK(silent.empty(), "every stop sounds from some keyboard; silent: " + silent);
  }
};
static RealSetEveryStopProbe g_realSetEveryStop;

// Unpacks a set's definitions and artwork with Masterpiece's own archive
// reader, solid RAR included, where no other tool on the machine reads them:
//
//   MP_PROBE_ARCHIVE=/path/Set.CompPkg.Hauptwerk.rar MP_PROBE_UNPACK=/dir mp_tests --only probe.archive.unpack
class ArchiveUnpackProbe final : public mp::test::Test {
public:
  ArchiveUnpackProbe() : Test("probe.archive.unpack", Category::Functional) {}
  void run() override {
    const char* archive = std::getenv("MP_PROBE_ARCHIVE");
    const char* dir = std::getenv("MP_PROBE_UNPACK");
    if (archive == nullptr || *archive == 0 || dir == nullptr || *dir == 0) return;
    mp::OrganArchive a;
    std::string error;
    MP_CHECK(a.open(archive, error), "the archive opens: " + error);
    MP_CHECK(a.index(error, {}, dir), "the archive is read: " + error);
    std::vector<std::string> damaged;
    MP_CHECK(a.unpackSmallFiles(dir, error, damaged), "its small files unpack: " + error);
    for (const auto& d : a.definitions()) std::printf("  definition: %s\n", d.c_str());
    std::printf("  %zu entries, %zu damaged\n", a.entries().size(), damaged.size());
  }
};
static ArchiveUnpackProbe g_archiveUnpack;

}  // namespace

#endif


// The app's performance check on a real set, as the menu runs it, with the
// processor fed block after block in place of the sound card. MP_PROBE_ODF
// the organ; MP_POLY_DATA the data folder the check may write to.
#include "../src/mp_ui/PerformanceCheckWindow.h"
#include "../src/mp_audio/DataFolder.h"
namespace {
const bool g_perfData = [] {
  if (const char* d = std::getenv("MP_POLY_DATA")) mp::setDataFolder(juce::File(juce::String::fromUTF8(d)));
  return true;
}();
class RealSetPerfCheckProbe final : public mp::test::Test {
public:
  RealSetPerfCheckProbe() : Test("probe.real-set.performance-check", Category::Functional) {}
  void run() override {
    const char* path = std::getenv("MP_PROBE_ODF");
    if (path == nullptr || std::getenv("MP_POLY_DATA") == nullptr) return;
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    proc.licenceAsker = [](const std::string&, const std::string&) { return true; };
    // The rate as a sound card tells it: without it a block has no time of
    // its own, and none is ever counted late.
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    const auto res = proc.loadOrgan(juce::File(juce::String::fromUTF8(path)), 0, false);
    proc.finishLoadingSamples();  // the probe plays faster than the clock
    MP_CHECK(res.ok, "the set loads");
    if (res.incomplete)
      std::printf("    load stopped early: samples %lld MB, free %lld MB, reserve %lld MB\n",
                  static_cast<long long>(res.samplesBytes >> 20), static_cast<long long>(res.freeBytes >> 20),
                  static_cast<long long>(res.reserveBytes >> 20));
    if (const char* w = std::getenv("MP_POLY_REALISM")) proc.setWindRealism(std::atoi(w));
    std::printf("    %d render threads\n", proc.renderThreadCount());
    juce::AudioBuffer<float> buf(2, 256);
    mp::ui::ProcessorPerfRig rig(proc);
    mp::PerformanceCheck check(rig);
    double now = 0.0;
    check.start(0, mp::ui::ProcessorPerfRig::available(true));
    const double blockMs = 256.0 * 1000.0 / 48000.0;
    using Clock = std::chrono::steady_clock;
    const auto since = [](Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); };
    // MP_POLY_FIRST: the player's own settings only, not every option.
    const bool first = std::getenv("MP_POLY_FIRST") != nullptr;
    Pace pace(blockMs);
    int keys = -1, stops = 0, most = 0, blocks = 0;
    double total = 0.0, worst = 0.0;
    while (check.running() && !(first && check.runIndex() > 0)) {
      pace.wait();
      buf.clear();
      juce::MidiBuffer none;
      const auto t0 = Clock::now();
      proc.processBlock(buf, none);
      const double ms = since(t0);
      total += ms, worst = std::max(worst, ms), ++blocks;
      most = std::max(most, proc.soundingVoices());
      now += blockMs;
      check.tick(static_cast<int64_t>(now));
      // Each step of the chord, and each stop drawn: its voices and its load.
      const int drawn = check.stopsNow();
      if (check.chordNow() != keys || drawn != stops) {
        if (keys > 0)
          std::printf("    check: %3d keys %3d stops %6d voices load %5.1f%% slowest %5.1f%% late so far %lld\n", keys, stops, most,
                      100.0 * total / blocks / blockMs, 100.0 * worst / blockMs, static_cast<long long>(proc.lateBlocksTotal()));
        std::fflush(stdout);
        keys = check.chordNow(), stops = drawn, most = blocks = 0, total = worst = 0.0;
      }
    }
    if (check.running()) check.cancel();
    std::printf("%s\n", mp::ui::perfCheckReport(proc, check).toRawUTF8());
    proc.releaseResources();
  }
};
static RealSetPerfCheckProbe g_realSetPerfCheck;
}  // namespace
