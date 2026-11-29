// The switch network of a real set, without its samples: every key, every
// coupler, every pipe a key asks for. Runs only when MP_PROBE_ODF names a
// definition:
//
//   MP_PROBE_ODF=/path/Organ.Organ_Hauptwerk_xml mp_tests --only probe.network
//   MP_PROBE_ARCHIVE=/path/01_Organ.CompPkg.Hauptwerk.rar mp_tests --only probe.network
//
// An archive is opened as the player opens one, straight from its RAR, and
// every definition in it is probed in turn.
// The set loads graphics-only (no audio read), every stop is drawn, and each
// key is pressed while pipeAsked records the pipes it reaches. Lines start
// with "NET " so a run over many sets can be gathered. MP_PROBE_SAMPLES names
// a file for every sample the definition names (package, file), to check
// against the archive's listing.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

using mp::Id;
using mp::test::Category;

struct Asked {
  std::set<Id> pipes, ranks;
  int unsampled = 0;  // pipes with no attack sample defined
};

class NetworkProbe final : public mp::test::Test {
public:
  NetworkProbe() : Test("probe.network", Category::Functional) {}
  void run() override {
    std::vector<juce::File> definitions;
    if (const char* odf = std::getenv("MP_PROBE_ODF"); odf != nullptr && *odf != 0)
      definitions.push_back(juce::File(juce::String::fromUTF8(odf)));
    if (const char* rar = std::getenv("MP_PROBE_ARCHIVE"); rar != nullptr && *rar != 0) {
      mp::MasterpieceProcessor opener;
      juce::String error;
      const auto found = opener.openPackagedOrgan(juce::File(juce::String::fromUTF8(rar)), error);
      std::printf("NET archive %s: %d definitions%s%s\n", rar, found.size(), error.isEmpty() ? "" : ", ",
                  error.toRawUTF8());
      MP_CHECK(!found.isEmpty(), std::string("the archive opens: ") + rar + " " + error.toStdString());
      for (const auto& f : found) definitions.push_back(f);
    }
    for (const auto& f : definitions) probe(f.getFullPathName().toStdString());
  }

  void probe(const std::string& definition) {
    const char* path = definition.c_str();
    std::printf("NET definition %s\n", path);
    mp::MasterpieceProcessor proc;
    juce::AudioBuffer<float> buf{2, 256};
    const auto block = [&](const juce::MidiBuffer& m = {}) {
      buf.clear();
      juce::MidiBuffer copy(m);
      proc.processBlock(buf, copy);
    };
    const auto blocks = [&](int n) {
      for (int i = 0; i < n; ++i) block();
    };
    // As a host does: the block size is what the processor's clock counts in,
    // and without it a chord never settles for a melody or bass coupler.
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    const auto loaded = proc.loadOrgan(juce::File(juce::String::fromUTF8(path)), 0, true);
    MP_CHECK(loaded.ok, std::string("the set loads: ") + path + " " + loaded.error);
    if (!loaded.ok) return;
    blocks(200);
    const auto& m = proc.organModel();

    // ---- inventory
    std::map<Id, Id> divisionOfRank;
    for (const auto& [sid, st] : m.stops) {
      for (const auto& sr : st.ranks) divisionOfRank.emplace(sr.rankId, st.divisionId);
      for (Id r : st.palletRanks) divisionOfRank.emplace(r, st.divisionId);
    }
    int tremulants = 0, couplers = 0, conditioned = 0;
    for (const auto& ka : m.keyActions)
      if (ka.conditionSwitchId != 0) ++conditioned;
    int pipes = 0, emptyPipes = 0;
    for (const auto& [rid, rank] : m.ranks)
      for (const auto& p : rank.pipes) {
        ++pipes;
        bool any = false;
        for (const auto& l : p.layers) any = any || !l.attacks.empty();
        if (!any) ++emptyPipes;
      }
    (void)tremulants;
    (void)couplers;
    std::printf("NET inventory: %zu keyboards, %zu divisions, %zu stops, %zu ranks, %d pipes (%d without an attack "
                "sample), %zu switches, %zu key actions (%d on a switch)\n",
                m.keyboards.size(), m.divisions.size(), m.stops.size(), m.ranks.size(), pipes, emptyPipes,
                m.switches.size(), m.keyActions.size(), conditioned);

    // ---- every sample the definition names
    if (const char* out = std::getenv("MP_PROBE_SAMPLES"); out != nullptr && *out != 0) {
      std::ofstream f(out, std::ios::app);  // one archive can hold several definitions
      f << "#\t" << juce::File(definition).getFileName().toStdString() << '\n';
      std::set<std::string> seen;
      for (const auto& [rid, rank] : m.ranks)
        for (const auto& p : rank.pipes)
          for (const auto& l : p.layers) {
            for (const auto& a : l.attacks)
              if (seen.insert(a.sample.packageId + "\t" + a.sample.fileName).second)
                f << a.sample.packageId << '\t' << a.sample.fileName << '\n';
            for (const auto& r : l.releases)
              if (seen.insert(r.sample.packageId + "\t" + r.sample.fileName).second)
                f << r.sample.packageId << '\t' << r.sample.fileName << '\n';
          }
      std::printf("NET samples named: %zu\n", seen.size());
    }

    // ---- recording
    Asked asked;
    proc.pipeAsked = [&](Id rankId, const mp::Pipe& pipe, int) {
      asked.pipes.insert(pipe.pipeId);
      asked.ranks.insert(rankId);
      bool any = false;
      for (const auto& l : pipe.layers) any = any || !l.attacks.empty();
      if (!any) ++asked.unsampled;
    };
    const auto press = [&](Id keyboard, int note) {
      proc.clearChannelAssignments();
      proc.setKeyboardForChannel(1, keyboard);
      asked = {};
      juce::MidiBuffer down;
      down.addEvent(juce::MidiMessage::noteOn(1, note, 0.8f), 0);
      block(down);
      // Past the 25 ms a chord takes to settle, when a melody or bass coupler
      // learns its key is the top or the bottom one.
      blocks(10);
      Asked got = asked;
      juce::MidiBuffer up;
      up.addEvent(juce::MidiMessage::noteOff(1, note), 0);
      block(up);
      blocks(4);
      return got;
    };
    const auto divisionsOf = [&](const Asked& a) {
      std::set<Id> d;
      for (Id r : a.ranks) {
        const auto it = divisionOfRank.find(r);
        d.insert(it != divisionOfRank.end() ? it->second : 0);
      }
      return d;
    };
    const auto names = [&](const std::set<Id>& divs) {
      std::string s;
      for (Id d : divs) {
        const auto it = m.divisions.find(d);
        s += (s.empty() ? "" : ", ") + (it != m.divisions.end() ? it->second.name : "?" + std::to_string(d));
      }
      return s.empty() ? std::string("nothing") : s;
    };
    const auto switchName = [&](Id sw) {
      const auto it = m.switches.find(sw);
      return it != m.switches.end() ? it->second.name : std::to_string(sw);
    };
    const auto setCondition = [&](Id sw, bool on) {
      proc.setSwitchEngaged(proc.playerSwitchFor(sw), on);
      proc.setSwitchEngaged(sw, on);
      blocks(3);
    };

    // Every stop drawn, every coupler off.
    for (const auto& s : proc.stopList())
      if (s.playable && !s.control) proc.setStopEngaged(s.stopId, true);
    std::set<Id> conditionSwitches;
    for (const auto& ka : m.keyActions)
      if (ka.conditionSwitchId != 0) conditionSwitches.insert(ka.conditionSwitchId);
    // Couplers as the organ loads them: an edge live while its switch is
    // disengaged is a unison, playing until its Unison Off is drawn, and a
    // selector pair (Norrfjarden's Eb/D#) has one side engaged.
    blocks(20);
    std::map<Id, bool> asLoaded;
    for (Id sw : conditionSwitches) asLoaded[sw] = proc.switchEngaged(sw);

    // ---- every key of every keyboard, couplers off
    int deadKeys = 0, unsampledAsks = 0, keysPressed = 0;
    // A keyboard's keys: its own count, or, where the definition lists them
    // key by key and leaves the count out, the span its key actions carry.
    const auto keyRange = [&](Id kid, const mp::Keyboard& kb) {
      if (kb.numKeys > 0) return std::make_pair(kb.firstMidiNote, kb.numKeys);
      int lo = 128, hi = -1;
      for (const auto& ka : m.keyActions)
        if (static_cast<Id>(ka.sourceKeyboard) == kid && ka.numKeys > 0) {
          lo = std::min(lo, ka.firstSourceNote);
          hi = std::max(hi, ka.firstSourceNote + ka.numKeys - 1);
        }
      if (hi < lo) return std::make_pair(36, 61);
      return std::make_pair(lo, hi - lo + 1);
    };
    // Whether each keyboard, every stop drawn, reaches a division at all.
    std::map<Id, bool> keyboardSounds;
    for (const auto& [kid, kb] : m.keyboards) {
      if (!kb.accessibleForInput) continue;
      const auto [first, count] = keyRange(kid, kb);
      int dead = 0, unsampled = 0;
      std::set<Id> divs;
      std::string deadList;
      std::vector<int> silent;
      int liveLo = 128, liveHi = -1;
      for (int k = 0; k < count; ++k) {
        const int note = first + k;
        const Asked a = press(kid, note);
        ++keysPressed;
        unsampled += a.unsampled;
        const auto d = divisionsOf(a);
        divs.insert(d.begin(), d.end());
        if (a.pipes.empty()) {
          silent.push_back(note);
        } else {
          liveLo = std::min(liveLo, note);
          liveHi = std::max(liveHi, note);
        }
      }
      // A keyboard that states no compass was pressed over a guessed range:
      // silent keys past its first and last sounding ones are off its compass,
      // not dead.
      for (int note : silent) {
        if (kb.numKeys <= 0 && liveHi >= liveLo && (note < liveLo || note > liveHi)) continue;
        ++dead;
        if (dead <= 6) deadList += (deadList.empty() ? "" : " ") + std::to_string(note);
      }
      keyboardSounds[kid] = std::any_of(divs.begin(), divs.end(), [](Id d) { return d != 0; });
      deadKeys += dead;
      unsampledAsks += unsampled;
      std::printf("NET keyboard %s (%d keys from %d): reaches %s; keys asking no pipe %d%s%s; pipes asked "
                  "without a sample %d\n",
                  kb.name.c_str(), kb.numKeys, kb.firstMidiNote, names(divs).c_str(), dead,
                  dead > 0 ? " e.g. " : "", deadList.c_str(), unsampled);
    }

    // ---- every coupler, one at a time, on the middle key of its source
    int silentCouplers = 0, tested = 0, emptyTargets = 0;
    for (const auto& ka : m.keyActions) {
      if (ka.conditionSwitchId == 0) continue;
      Id kb = static_cast<Id>(ka.sourceKeyboard);
      if (kb == 0 || m.keyboards.count(kb) == 0) continue;
      const auto& keyboard = m.keyboards.at(kb);
      const auto [kbFirst, kbCount] = keyRange(kb, keyboard);
      const int note = ka.numKeys > 0 ? ka.firstSourceNote + ka.numKeys / 2 : kbFirst + kbCount / 2;
      setCondition(ka.conditionSwitchId, !ka.conditionWhenEngaged);
      const Asked off = press(kb, note);
      setCondition(ka.conditionSwitchId, ka.conditionWhenEngaged);
      const Id playerSw = proc.playerSwitchFor(ka.conditionSwitchId);
      const bool switchHeld = proc.switchEngaged(ka.conditionSwitchId) == ka.conditionWhenEngaged;
      const Asked on = press(kb, note);
      setCondition(ka.conditionSwitchId, !ka.conditionWhenEngaged);
      const Asked after = press(kb, note);
      ++tested;
      std::set<Id> gained;
      for (Id d : divisionsOf(on))
        if (divisionsOf(off).count(d) == 0) gained.insert(d);
      const bool adds = on.pipes.size() > off.pipes.size();
      // A coupler into a division with nothing shipped to play (a demo's
      // missing stops) has nothing to add: noted, not flagged.
      bool targetEmpty = !ka.destIsKeyboard;
      if (targetEmpty)
        for (const auto& st : proc.stopList())
          if (st.divisionId == static_cast<Id>(ka.destDivision) && st.playable && !st.control) targetEmpty = false;
      // A coupler onto a keyboard that reaches no division of its own, all
      // stops drawn: a demo's manual shipped without its stops.
      if (ka.destIsKeyboard) {
        const auto ks = keyboardSounds.find(static_cast<Id>(ka.destKeyboard));
        targetEmpty = ks != keyboardSounds.end() && !ks->second;
      }
      if (!adds && targetEmpty) ++emptyTargets;
      const bool resets = after.pipes == off.pipes;
      const std::string dest = ka.destIsKeyboard ? "keyboard " + std::to_string(ka.destKeyboard)
                                                 : "division " + names(std::set<Id>{static_cast<Id>(ka.destDivision)});
      std::printf("NET coupler %s: keyboard %s to %s%s, key %d: pipes %zu off, %zu on (+%s)%s%s%s\n",
                  switchName(ka.conditionSwitchId).c_str(), keyboard.name.c_str(), dest.c_str(),
                  ka.midiIncrement != 0 ? (" at " + std::to_string(ka.midiIncrement)).c_str() : "", note,
                  off.pipes.size(), on.pipes.size(), names(gained).c_str(),
                  adds ? "" : (targetEmpty ? "  (target ships nothing to play)" : "  <-- NO EFFECT"),
                  resets ? "" : "  <-- DIFFERENT AFTER OFF", on.unsampled > 0 ? "  <-- UNSAMPLED PIPES" : "");
      if (!adds && !targetEmpty) {
        ++silentCouplers;
        std::printf("NET   its switch %lld (player's %lld, %s), type %d, keys %d from %d: %s\n",
                    static_cast<long long>(ka.conditionSwitchId), static_cast<long long>(playerSw),
                    switchName(playerSw).c_str(), ka.actionType, ka.numKeys, ka.firstSourceNote,
                    switchHeld ? "held as set" : "did not stay as set");
        // MP_PROBE_TRACE: the key pressed again with the coupler on, and the
        // processor's own account of where it went.
        if (std::getenv("MP_PROBE_TRACE") != nullptr) {
          struct Out final : juce::Logger {
            void logMessage(const juce::String& m) override { std::printf("NET   trace: %s\n", m.toRawUTF8()); }
          } out;
          auto* before = juce::Logger::getCurrentLogger();
          juce::Logger::setCurrentLogger(&out);
          setCondition(ka.conditionSwitchId, ka.conditionWhenEngaged);
          proc.setMidiLogging(true);
          press(kb, note);
          proc.setMidiLogging(false);
          setCondition(ka.conditionSwitchId, !ka.conditionWhenEngaged);
          juce::Logger::setCurrentLogger(before);
        }
        // What the division it couples to has to sound: its stops, drawn or not.
        if (!ka.destIsKeyboard) {
          std::string list;
          int n = 0;
          for (const auto& st : proc.stopList())
            if (st.divisionId == static_cast<Id>(ka.destDivision) && n++ < 12)
              list += (list.empty() ? "" : ", ") + st.name + (proc.stopEngaged(st.stopId) ? " [drawn]" : " [in]") +
                      (st.playable ? "" : " [not playable]") + (st.control ? " [control]" : "");
          std::printf("NET   its division's stops: %s\n", list.empty() ? "none" : list.c_str());
        }
      }
      for (const auto& [sw, on] : asLoaded)
        if (proc.switchEngaged(sw) != on) setCondition(sw, on);
    }
    std::printf("NET summary: %d keys pressed, %d ask no pipe, %d pipe asks without a sample; %d switched key "
                "actions, %d with no effect, %d into divisions with nothing to play\n",
                keysPressed, deadKeys, unsampledAsks, tested, silentCouplers, emptyTargets);
  }
};
static NetworkProbe g_networkProbe;

}  // namespace

#endif
