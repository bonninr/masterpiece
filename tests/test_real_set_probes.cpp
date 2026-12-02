// Probes on a real sample set, for what a fixture cannot stand in for: a
// publisher's own wiring of couplers and crescendo. They run only when
// MP_PROBE_ODF names a definition, and pass with nothing to say otherwise:
//
//   MP_PROBE_ODF=/path/Friesach.Organ_Hauptwerk_xml mp_tests --only probe.real-set
//
// Each prints what it found, so a run on a set is a record of it.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_archive/OrganArchive.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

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

struct Rig {
  mp::MasterpieceProcessor proc;
  juce::AudioBuffer<float> buf{2, 256};
  void block(const juce::MidiBuffer& m = {}) {
    buf.clear();
    juce::MidiBuffer copy(m);
    proc.processBlock(buf, copy);
  }
  void blocks(int n) {
    for (int i = 0; i < n; ++i) block();
  }
  bool load(const char* path) {
    // The rate as a host sets it: timed linkages (swell inertia, tremulant
    // crossfades) only move with time when the processor knows its rate.
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    if (!proc.loadOrgan(juce::File(juce::String::fromUTF8(path)), 0, false).ok) return false;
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
    const auto allIn = [&] {
      for (const auto& s : stops)
        if (registered.count(s.stopId) != 0) r.proc.setStopEngaged(s.stopId, false);
      for (const auto& k : knobs) r.proc.setSwitchEngaged(k.first, false);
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

// How a set's tremulant reaches its tremmed recordings (#1297, Sherborne):
// the ranks whose layers play "Tremmed" samples, the controls that weigh and
// choose those layers, the alternate ranks a switch swaps in, and what each
// of these reads with every tremulant knob off and then drawn.
class RealSetTremmedProbe final : public mp::test::Test {
public:
  RealSetTremmedProbe() : Test("probe.real-set.tremmed", Category::Functional) {}
  void run() override {
    const char* path = probeDefinition();
    if (path == nullptr) return;
    Rig r;
    MP_CHECK(r.load(path), std::string("the set loads: ") + path);
    const auto& m = r.proc.organModel();
    const auto lower = [](std::string s) {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      return s;
    };
    const auto tremmed = [&](const mp::PipeLayer& l) {
      for (const auto& a : l.attacks)
        if (lower(a.sample.fileName).find("trem") != std::string::npos) return true;
      return false;
    };
    const auto controlName = [&](mp::Id c) -> std::string {
      if (c == 0) return "none";
      const auto it = m.continuousControls.find(c);
      return std::to_string(c) + " \"" + (it != m.continuousControls.end() ? it->second.name : "?") + "\"";
    };
    // The controls tremmed and plain layers read, and one rank's layers as an example.
    std::set<mp::Id> controls;
    int ranks = 0;
    for (const auto& [rankId, rank] : m.ranks) {
      bool any = false;
      for (const auto& p : rank.pipes)
        for (const auto& l : p.layers) any = any || tremmed(l);
      if (!any) continue;
      if (++ranks <= 4 && !rank.pipes.empty()) {
        std::printf("  rank %lld \"%s\": %zu pipes, %zu layers on its first\n", static_cast<long long>(rankId),
                    rank.name.c_str(), rank.pipes.size(), rank.pipes.front().layers.size());
        for (const auto& l : rank.pipes.front().layers)
          std::printf("    layer %lld %s: %s, amp %s, attack choice %s\n", static_cast<long long>(l.layerId),
                      tremmed(l) ? "tremmed" : "plain",
                      l.attacks.empty() ? "no attack" : l.attacks.front().sample.fileName.c_str(),
                      controlName(l.ampScalingControlId).c_str(), controlName(l.attackSelectControlId).c_str());
      }
      for (const auto& p : rank.pipes)
        for (const auto& l : p.layers) {
          if (l.ampScalingControlId != 0) controls.insert(l.ampScalingControlId);
          if (l.attackSelectControlId != 0) controls.insert(l.attackSelectControlId);
        }
    }
    std::printf("  %d ranks with tremmed layers, %zu controls on their layers\n", ranks, controls.size());
    int alternates = 0;
    std::set<mp::Id> altSwitches;
    for (const auto& [stopId, stop] : m.stops)
      for (const auto& e : stop.ranks)
        if (e.alternateRankId != 0) {
          ++alternates;
          altSwitches.insert(e.alternateSwitchId);
          if (alternates <= 3) {
            const auto a = m.ranks.find(e.alternateRankId);
            std::printf("  stop \"%s\": alternate rank \"%s\" on switch %lld\n", stop.name.c_str(),
                        a != m.ranks.end() ? a->second.name.c_str() : "?", static_cast<long long>(e.alternateSwitchId));
          }
        }
    std::printf("  %d alternate ranks, on %zu switches\n", alternates, altSwitches.size());
    std::vector<mp::Id> knobs;
    for (const auto& [id, sw] : m.switches)
      if (lower(sw.name).find("trem") != std::string::npos && sw.name.rfind("__", 0) != 0) {
        knobs.push_back(id);
        std::printf("  switch %lld \"%s\": clickable %d, input %d, on %d\n", static_cast<long long>(id),
                    sw.name.c_str(), sw.clickable ? 1 : 0, sw.accessibleForInput ? 1 : 0,
                    r.proc.switchEngaged(id) ? 1 : 0);
      }
    // The switches the linkages into those controls wait on.
    std::set<mp::Id> conditions;
    for (const auto& l : m.controlLinkages)
      if (controls.count(l.destControlId) != 0 && l.conditionSwitchId != 0) conditions.insert(l.conditionSwitchId);
    const auto readings = [&] {
      std::string s;
      int shown = 0;
      for (const mp::Id c : controls)
        if (++shown <= 12) s += " " + std::to_string(c) + "=" + std::to_string(r.proc.continuousControlValue(c));
      for (const mp::Id w : altSwitches) s += " sw" + std::to_string(w) + "=" + (r.proc.switchEngaged(w) ? "on" : "off");
      for (const mp::Id w : conditions) s += " cond" + std::to_string(w) + "=" + (r.proc.switchEngaged(w) ? "on" : "off");
      return s;
    };
    // Each stop that plays a tremmed rank: all its ranks, and the level each
    // one's layer reads, with the tremulant off and drawn.
    std::vector<mp::Id> tremStops;
    for (const auto& [stopId, stop] : m.stops)
      for (const auto& e : stop.ranks) {
        const auto rk = m.ranks.find(e.rankId);
        if (rk == m.ranks.end() || rk->second.pipes.empty()) continue;
        bool t = false;
        for (const auto& l : rk->second.pipes.front().layers) t = t || tremmed(l);
        if (t) {
          tremStops.push_back(stopId);
          break;
        }
      }
    std::printf("  %zu stops play a tremmed rank\n", tremStops.size());
    const auto levels = [&](mp::Id stopId) {
      std::string s;
      for (const auto& e : m.stops.at(stopId).ranks) {
        const auto rk = m.ranks.find(e.rankId);
        if (rk == m.ranks.end() || rk->second.pipes.empty() || rk->second.pipes.front().layers.empty()) continue;
        const mp::Id c = rk->second.pipes.front().layers.front().ampScalingControlId;
        s += "\n      " + rk->second.name + ": level " + std::to_string(c) + "=" +
             std::to_string(c != 0 ? r.proc.continuousControlValue(c) : -1);
      }
      return s;
    };
    const mp::Id playKnob = knobs.empty() ? 0 : knobs.front();
    for (size_t i = 0; i < tremStops.size() && i < 3; ++i) {
      for (const mp::Id k : knobs) r.proc.setSwitchEngaged(k, false);
      r.blocks(400);
      std::printf("    stop \"%s\", tremulant off:%s\n", m.stops.at(tremStops[i]).name.c_str(),
                  levels(tremStops[i]).c_str());
      if (playKnob != 0) r.proc.setSwitchEngaged(playKnob, true);
      r.blocks(400);
      std::printf("    tremulant drawn:%s\n", levels(tremStops[i]).c_str());
    }
    // Played through pallets: each stop whose name a tremmed rank carries,
    // drawn alone, a key held on every keyboard, the ranks whose pallets open
    // with the tremulant off and drawn.
    const auto openRanks = [&] {
      std::set<std::string> out;
      for (const auto& [kid, kb] : m.keyboards) {
        (void)kb;
        r.proc.clearChannelAssignments();
        r.proc.setKeyboardForChannel(1, kid);
        r.blocks(5);
        juce::MidiBuffer down;
        down.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
        r.block(down);
        // The sound itself: a set whose tremmed recordings are silenced
        // goes quiet with the tremulant drawn only if the crossfade reaches
        // the voices.
        double energy = 0.0;
        for (int b = 0; b < 20; ++b) {
          r.block();
          for (int ch = 0; ch < r.buf.getNumChannels(); ++ch)
            for (int f = 0; f < r.buf.getNumSamples(); ++f) energy += double(r.buf.getSample(ch, f)) * r.buf.getSample(ch, f);
        }
        const double rms = std::sqrt(energy / (20.0 * r.buf.getNumChannels() * r.buf.getNumSamples()));
        char heard[64];
        std::snprintf(heard, sizeof heard, "(output %.1f dB)", rms > 0.0 ? 20.0 * std::log10(rms) : -999.0);
        out.insert(heard);
        for (const auto& [rankId, rank] : m.ranks) {
          (void)rankId;
          if (rank.isNoise || rank.noiseEffect) continue;
          for (const auto& p : rank.pipes)
            if (p.palletSwitchId != 0 && r.proc.switchEngaged(p.palletSwitchId)) {
              const mp::Id c = p.layers.empty() ? 0 : p.layers.front().ampScalingControlId;
              out.insert(rank.name + ", level " + std::to_string(c) + "=" +
                         std::to_string(c != 0 ? r.proc.continuousControlValue(c) : -1));
              break;
            }
        }
        out.insert("(tone voices sounding: " + std::to_string(r.proc.soundingTonePipes()) + ")");
        juce::MidiBuffer up;
        up.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        r.block(up);
        r.blocks(20);
      }
      return out;
    };
    const auto registered = registrationStops(r.proc);
    int checked = 0;
    for (const auto& s : r.proc.stopList()) {
      if (checked >= 2 || registered.count(s.stopId) == 0) continue;
      bool hasTremmed = false;
      for (const auto& [rankId, rank] : m.ranks)
        if (rank.name.find(s.name.substr(s.name.find_first_not_of(' '))) != std::string::npos &&
            lower(rank.name).find("tremmed") != std::string::npos)
          hasTremmed = true;
      if (!hasTremmed) continue;
      ++checked;
      for (const auto& o : r.proc.stopList())
        if (registered.count(o.stopId) != 0) r.proc.setStopEngaged(o.stopId, false);
      for (const mp::Id k : knobs) r.proc.setSwitchEngaged(k, false);
      r.proc.setStopEngaged(s.stopId, true);
      r.blocks(400);
      std::string offRanks, onRanks;
      for (const auto& n : openRanks()) offRanks += "\n      " + n;
      if (playKnob != 0) r.proc.setSwitchEngaged(playKnob, true);
      r.blocks(400);
      for (const auto& n : openRanks()) onRanks += "\n      " + n;
      std::printf("    \"%s\" drawn, tremulant off, pallets open:%s\n    tremulant drawn, pallets open:%s\n",
                  s.name.c_str(), offRanks.c_str(), onRanks.c_str());
      r.proc.setStopEngaged(s.stopId, false);
    }
    for (const mp::Id k : knobs) r.proc.setSwitchEngaged(k, false);
    r.blocks(200);
    const std::string off = readings();
    std::printf("  every tremulant off:%s\n", off.c_str());
    const auto values = [&] {
      std::vector<int> v;
      for (const mp::Id c : controls) v.push_back(r.proc.continuousControlValue(c));
      return v;
    };
    const std::vector<int> offValues = values();
    bool moved = false;
    for (const mp::Id k : knobs) {
      const auto& sw = m.switches.at(k);
      if (!sw.clickable && !sw.accessibleForInput) continue;
      r.proc.setSwitchEngaged(k, true);
      r.blocks(200);
      const std::string on = readings();
      std::printf("  \"%s\" drawn:%s\n", sw.name.c_str(), on.c_str());
      moved = moved || values() != offValues;
      r.proc.setSwitchEngaged(k, false);
      r.blocks(200);
    }
    MP_CHECK(ranks == 0 || moved, "a tremulant knob changes what the tremmed layers read");
  }
};
static RealSetTremmedProbe g_realSetTremmed;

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
