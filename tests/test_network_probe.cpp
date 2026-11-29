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
#include <cmath>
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
  std::map<Id, std::set<int>> rankNotes;  // per rank, the notes its samples sound
};

// The note a sample was taken at, by what the set says of it: the declared
// note or pitch where the definition gives one, else the number its file name
// starts with ("060-C.wav"). -1 where nothing says.
int sampleNote(const mp::SampleRef& s) {
  if (s.pitchMethodCode == 3 && s.midiNote >= 0) return s.midiNote;
  if (s.pitchMethodCode == 4 && s.pitchHz > 0.0)
    return static_cast<int>(std::lround(69.0 + 12.0 * std::log2(s.pitchHz / 440.0)));
  std::string name = s.fileName;
  for (char& c : name)
    if (c == '\\') c = '/';
  if (const auto slash = name.rfind('/'); slash != std::string::npos) name = name.substr(slash + 1);
  size_t i = 0;
  while (i < name.size() && name[i] >= '0' && name[i] <= '9') ++i;
  if (i > 0 && i <= 3) return std::atoi(name.substr(0, i).c_str());
  if (s.midiNote >= 0) return s.midiNote;
  return -1;
}

// The number a sample's file name starts with ("060-C.wav"), or -1.
int fileNote(const mp::SampleRef& s) {
  std::string name = s.fileName;
  for (char& c : name)
    if (c == '\\') c = '/';
  if (const auto slash = name.rfind('/'); slash != std::string::npos) name = name.substr(slash + 1);
  size_t i = 0;
  while (i < name.size() && name[i] >= '0' && name[i] <= '9') ++i;
  return i > 0 && i <= 3 ? std::atoi(name.substr(0, i).c_str()) : -1;
}

// The note a pipe sounds: the one the definition gives it, which the engine
// tunes its sample to. A composite may lend one sample to several pipes
// (Large Dutch's pedal tops), so the file's own note is not the pipe's.
int pipeNote(const mp::Pipe& pipe) {
  for (const auto& l : pipe.layers)
    if (!l.attacks.empty()) return pipe.midiNote;
  return -1;
}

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
    // The couplers Masterpiece adds (pairs, octaves, bass and melody) are
    // real switches once offered, so the coupler pass checks them as well.
    // MP_PROBE_EXTRAS=0 leaves them out, to probe the set as it ships.
    const char* extras = std::getenv("MP_PROBE_EXTRAS");
    const bool withExtras = extras == nullptr || std::string(extras) != "0";
    proc.setProgramCouplers(withExtras);
    proc.setBassCouplers(withExtras);
    std::printf("NET program couplers: %s\n", withExtras ? "on" : "off");
    const auto loaded = proc.loadOrgan(juce::File(juce::String::fromUTF8(path)), 0, true);
    MP_CHECK(loaded.ok, std::string("the set loads: ") + path + " " + loaded.error);
    if (!loaded.ok) return;
    blocks(200);
    const auto& m = proc.organModel();

    // MP_PROBE_MOVE=<switch name> MP_PROBE_WATCH=<part of names>: press one
    // switch as a player does and print the watched switches block by block.
    if (const char* mv = std::getenv("MP_PROBE_MOVE"); mv != nullptr && *mv != 0) {
      const std::string watch = std::getenv("MP_PROBE_WATCH") != nullptr ? std::getenv("MP_PROBE_WATCH") : "";
      Id moved = 0;
      std::vector<Id> watched;
      for (const auto& [id, sw] : m.switches) {
        if (sw.name == mv) moved = id;
        if (!watch.empty() && ("|" + watch + "|").find("|" + sw.name + "|") != std::string::npos) watched.push_back(id);
      }
      std::sort(watched.begin(), watched.end());
      const auto line = [&](const char* when) {
        std::string s;
        for (Id w : watched) s += (proc.switchEngaged(w) ? "1" : "0");
        std::printf("NET trace %-8s %s\n", when, s.c_str());
      };
      for (Id w : watched) {
        const auto& sw = m.switches.at(w);
        std::printf("NET watch %lld %s latching %d\n", static_cast<long long>(w), sw.name.c_str(), sw.latching ? 1 : 0);
        for (const auto& l : m.switchLinkages)
          if (l.destSwitchId == w)
            std::printf("NET   wire from %lld (%s) if %d, cond %lld if %d, actions %d/%d\n",
                        static_cast<long long>(l.sourceSwitchId),
                        m.switches.count(l.sourceSwitchId) ? m.switches.at(l.sourceSwitchId).name.c_str() : "?",
                        l.sourceWhenEngaged ? 1 : 0, static_cast<long long>(l.conditionSwitchId),
                        l.conditionWhenEngaged ? 1 : 0, l.engageAction, l.disengageAction);
      }
      if (const char* direct = std::getenv("MP_PROBE_DIRECT"); direct != nullptr && *direct != 0)
        for (const auto& [id, sw] : m.switches)
          if (sw.name == direct) {
            proc.setSwitchEngaged(id, !proc.switchEngaged(id));
            blocks(5);
            line("direct");
            proc.setSwitchEngaged(id, !proc.switchEngaged(id));
            blocks(5);
            line("back");
          }
      std::printf("NET move %lld %s, latching %d, now %d\n", static_cast<long long>(moved), mv,
                  m.switches.count(moved) ? m.switches.at(moved).latching : -1, proc.switchEngaged(moved) ? 1 : 0);
      line("before");
      proc.setSwitchEngaged(moved, !proc.switchEngaged(moved));
      line("set");
      for (int i = 1; i <= 10; ++i) {
        blocks(i < 5 ? 1 : 20);
        line(("blk" + std::to_string(i)).c_str());
      }
      return;
    }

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

    // ---- every release on its own pipe's note
    // A release taken from another note sounds that note when the key comes
    // up. Compared with the pipe's own attack, in the same layer.
    int releasesChecked = 0, releasesOff = 0, releasesRetuned = 0;
    // Rank -> the pipes (by note) with a release of another note, for a tally
    // past the first twenty lines.
    std::map<std::string, std::set<int>> releasesOffByRank;
    for (const auto& [rid, rank] : m.ranks)
      for (const auto& p : rank.pipes)
        for (const auto& l : p.layers) {
          if (l.attacks.empty()) continue;
          const auto& at = l.attacks.front().sample;
          for (const auto& r : l.releases) {
            // Like with like: both file names where both carry a number, else
            // what the set declares of each. A 4' rank files its pipes under
            // the key (038) and may declare the pitch it sounds (50).
            const bool byName = fileNote(at) >= 0 && fileNote(r.sample) >= 0;
            const int attack = byName ? fileNote(at) : sampleNote(at);
            const int rel = byName ? fileNote(r.sample) : sampleNote(r.sample);
            if (attack < 0) continue;
            if (rel < 0 || r.sample.fileName == l.attacks.front().sample.fileName) continue;
            ++releasesChecked;
            // A release recorded on another note whose pitch the set declares
            // is retuned to the attack by the engine (the two recorded pitches
            // rescale it): the right note, played from a neighbour's take
            // (Swieta Lipka's extension pipes, both attack and release
            // borrowed). Counted, not flagged.
            if (rel != attack) {
              // The pitch the engine gives each one, by the set's own method;
              // a pitch "in the file" (code 1) read here from the file's name,
              // the WAV itself not being opened.
              const auto pitchOf = [&](const mp::SampleRef& s) {
                mp::SamplePitchInputs in;
                in.methodCode = s.pitchMethodCode;
                in.exactHz = s.pitchHz;
                in.normalMidiNote = s.midiNote;
                in.rankBasePitch64ftHarmonicNum = s.rankBasePitch64ftHarmonicNum;
                in.fileName = s.fileName;
                if (s.pitchMethodCode == 1) in.fileMidiNote = fileNote(s);
                return mp::resolveSamplePitch(in, 440.0, m.basePitchHz).hz;
              };
              const double aHz = pitchOf(at), rHz = pitchOf(r.sample);
              if (aHz > 0.0 && rHz > 0.0 &&
                  std::abs(12.0 * std::log2(aHz / rHz) - static_cast<double>(attack - rel)) < 0.5) {
                ++releasesRetuned;
                continue;
              }
            }
            if (rel != attack) releasesOffByRank[rank.name].insert(p.midiNote);
            if (rel != attack && ++releasesOff <= 20)
              std::printf("NET   release of another note: rank %s, pipe %d: attack %s (note %d), release %s (note %d)"
                          "  <-- RELEASE NOTE\n",
                          rank.name.c_str(), p.midiNote, l.attacks.front().sample.fileName.c_str(), attack,
                          r.sample.fileName.c_str(), rel);
          }
        }
    std::printf("NET releases: %d checked against their attack, %d on another note (%d more recorded on another "
                "note and retuned by the pitch the set declares)\n",
                releasesChecked, releasesOff, releasesRetuned);
    for (const auto& [name, notes] : releasesOffByRank) {
      std::string list;
      for (int n : notes) list += (list.empty() ? "" : " ") + std::to_string(n);
      std::printf("NET   releases of another note in rank %s: pipes %s\n", name.c_str(), list.c_str());
    }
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
      if (const int n = pipeNote(pipe); n >= 0) asked.rankNotes[rankId].insert(n);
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
    const auto drawAll = [&] {
      for (const auto& s : proc.stopList())
        if (s.playable && !s.control) proc.setStopEngaged(s.stopId, true);
    };
    drawAll();
    blocks(5);
    // Stops another one's drawing pushes back in: drawstops wired to cancel
    // each other (Cembalo Mietke's Pleno and its single registers). A manual
    // left with none of its own drawn is tried with each of them.
    std::vector<Id> pushedOff;
    for (const auto& s : proc.stopList())
      if (s.playable && !s.control && !proc.stopEngaged(s.stopId)) pushedOff.push_back(s.stopId);
    if (!pushedOff.empty()) {
      std::string list;
      for (const auto& s : proc.stopList())
        if (std::find(pushedOff.begin(), pushedOff.end(), s.stopId) != pushedOff.end())
          list += (list.empty() ? "" : ", ") + s.name;
      std::printf("NET drawn together: %zu stops pushed off by others drawn after them: %s\n", pushedOff.size(),
                  list.c_str());
    }
    std::set<Id> conditionSwitches;
    for (const auto& ka : m.keyActions)
      if (ka.conditionSwitchId != 0) conditionSwitches.insert(ka.conditionSwitchId);
    // Couplers as the organ loads them: an edge live while its switch is
    // disengaged is a unison, playing until its Unison Off is drawn, and a
    // selector pair (Norrfjarden's Eb/D#) has one side engaged.
    blocks(20);
    // MP_PROBE_PRESS=<keyboard>:<note>[:<switch name>]: the pipes one key asks
    // for, every stop drawn, and again with the named switch moved.
    if (const char* pr = std::getenv("MP_PROBE_PRESS"); pr != nullptr && *pr != 0) {
      const std::string spec = pr;
      const auto c1 = spec.find(':');
      const auto c2 = spec.find(':', c1 + 1);
      const Id kid = std::atoll(spec.substr(0, c1).c_str());
      const int note = std::atoi(spec.substr(c1 + 1, c2 - c1 - 1).c_str());
      for (const auto& s : proc.stopList())
        std::printf("NET stop %lld %s, division %lld: %s\n", static_cast<long long>(s.stopId), s.name.c_str(),
                    static_cast<long long>(s.divisionId), proc.stopEngaged(s.stopId) ? "drawn" : "off");
      const auto show = [&](const char* when) {
        const Asked a = press(kid, note);
        std::string r;
        for (Id x : a.ranks) r += " " + std::to_string(x);
        std::printf("NET press %s: %zu pipes, ranks%s\n", when, a.pipes.size(), r.c_str());
      };
      show("as drawn");
      if (c2 != std::string::npos)
        for (const auto& [id, sw] : m.switches)
          if (sw.name == spec.substr(c2 + 1)) {
            setCondition(id, !proc.switchEngaged(id));
            blocks(5);
            std::printf("NET moved %lld, now %d\n", static_cast<long long>(id), proc.switchEngaged(id) ? 1 : 0);
            show("moved");
          }
      return;
    }
    std::map<Id, bool> asLoaded;
    for (Id sw : conditionSwitches) asLoaded[sw] = proc.switchEngaged(sw);

    // ---- every key of every keyboard, couplers off
    int deadKeys = 0, unsampledAsks = 0, keysPressed = 0, wrongPitch = 0, rankGaps = 0, rankHoles = 0;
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
    // A key the set switches off on purpose: an option switch (a compass
    // selection, a short octave) gates the wires from it. Each switch that
    // gates a wire, moved in turn: the one that makes the key sound, or 0.
    // The couplers come first: a coupling manual (Oloron's Accoupleur) plays
    // nothing until one of its couplers into a division is drawn.
    std::vector<Id> gateSwitches;
    std::set<Id> couplerGates;
    {
      std::set<Id> seen;
      const auto addGate = [&](Id sw, bool coupler) {
        const Id g = proc.playerSwitchFor(sw);
        const auto it = m.switches.find(g);
        if (it == m.switches.end() || !it->second.latching || !seen.insert(g).second) return;
        gateSwitches.push_back(g);
        if (coupler) couplerGates.insert(g);
      };
      for (const auto& ka : m.keyActions)
        if (ka.conditionSwitchId != 0) addGate(ka.conditionSwitchId, true);
      for (const auto& l : m.switchLinkages)
        if (l.conditionSwitchId != 0) addGate(l.conditionSwitchId, false);
    }
    std::map<std::pair<Id, int>, std::pair<Id, std::set<Id>>> keyGates;  // (keyboard, key) -> gate, ranks it brings
    // Couplers count as gates only for a keyboard silent on every key: on a
    // manual that plays, a coupler carrying a dead key elsewhere would hide it.
    const auto gateFor = [&](Id kid, int key, bool couplersToo = false) -> const std::pair<Id, std::set<Id>>& {
      const auto k = std::make_pair(kid, couplersToo ? -key - 1 : key);
      if (const auto it = keyGates.find(k); it != keyGates.end()) return it->second;
      std::pair<Id, std::set<Id>> found{0, {}};
      int tried = 0;
      for (Id g : gateSwitches) {
        if (!couplersToo && couplerGates.count(g)) continue;
        if (++tried > 400) break;
        const bool was = proc.switchEngaged(g);
        setCondition(g, !was);
        blocks(5);
        const Asked a = press(kid, key);
        setCondition(g, was);
        blocks(5);
        if (!a.ranks.empty()) {
          found = {g, a.ranks};
          break;
        }
      }
      return keyGates[k] = found;
    };
    int keysGated = 0, emptyManuals = 0, keysPastPipework = 0;
    // Whether each keyboard, every stop drawn, reaches a division at all.
    std::map<Id, bool> keyboardSounds;
    std::set<Id> heardOnKeys;  // ranks some key sounds, every stop drawn
    for (const auto& [kid, kb] : m.keyboards) {
      if (!kb.accessibleForInput) continue;
      const auto [first, count] = keyRange(kid, kb);
      int dead = 0, unsampled = 0;
      std::set<Id> divs;
      std::string deadList;
      std::vector<int> silent;
      int liveLo = 128, liveHi = -1;
      std::map<int, std::map<Id, std::set<int>>> notesByKey;  // key -> rank -> sample notes
      // Silent in the middle with every stop drawn, while stops were pushed
      // off: drawn again one at a time until the manual speaks.
      bool redrawn = false;
      if (!pushedOff.empty() && press(kid, first + count / 2).pipes.empty())
        for (Id st : pushedOff) {
          proc.setStopEngaged(st, true);
          blocks(5);
          if (!press(kid, first + count / 2).pipes.empty()) {
            std::printf("NET   %s: silent with every stop drawn, plays with %s drawn again\n", kb.name.c_str(),
                        [&] {
                          for (const auto& s : proc.stopList())
                            if (s.stopId == st) return s.name;
                          return std::to_string(st);
                        }().c_str());
            redrawn = true;
            break;
          }
          drawAll();
          blocks(5);
        }
      for (int k = 0; k < count; ++k) {
        const int note = first + k;
        const Asked a = press(kid, note);
        notesByKey[note] = a.rankNotes;
        heardOnKeys.insert(a.ranks.begin(), a.ranks.end());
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
      // Keys past the pipework: silent at the top or the bottom of a manual
      // that accepts more keys than its ranks reach (Obervellach's GrandOrgue
      // manuals take 58 keys, their ranks end four below). Said so only when
      // every rank the manual sounds has given every note it holds: a range
      // lost along the way leaves notes of some rank unheard.
      bool pipeworkUsedUp = liveHi >= liveLo;
      {
        std::map<Id, std::set<int>> heard;
        for (const auto& [key, rn] : notesByKey)
          for (const auto& [r, ns] : rn) heard[r].insert(ns.begin(), ns.end());
        for (const auto& [r, ns] : heard) {
          const auto it = m.ranks.find(r);
          if (it == m.ranks.end()) continue;
          for (const auto& pp : it->second.pipes) {
            const int n = pipeNote(pp);
            if (n >= 0 && !ns.count(n)) pipeworkUsedUp = false;
          }
        }
      }
      int pastPipes = 0;
      for (int note : silent) {
        if (kb.numKeys <= 0 && liveHi >= liveLo && (note < liveLo || note > liveHi)) continue;
        if (pipeworkUsedUp && (note < liveLo || note > liveHi)) {
          ++pastPipes;
          ++keysPastPipework;
          continue;
        }
        if (const auto& g = gateFor(kid, note, static_cast<int>(silent.size()) == count); g.first != 0) {
          if (++keysGated <= 5)
            std::printf("NET   %s, key %d: plays only with %s %s, %s\n", kb.name.c_str(), note,
                        switchName(g.first).c_str(), proc.switchEngaged(g.first) ? "off" : "on",
                        couplerGates.count(g.first) ? "a coupler of this coupling manual" : "an option of the set");
          continue;
        }
        ++dead;
        if (dead <= 6) deadList += (deadList.empty() ? "" : " ") + std::to_string(note);
      }
      keyboardSounds[kid] = std::any_of(divs.begin(), divs.end(), [](Id d) { return d != 0; });
      // A manual silent on every key whose own divisions have no stop shipped
      // to play: a demo's empty manual (Munich's Auxiliarwerk), not dead keys.
      if (dead > 0 && dead == count) {
        std::set<Id> ownDivs;
        if (kb.primaryDivisionHint != 0) ownDivs.insert(kb.primaryDivisionHint);
        for (const auto& ka : m.keyActions)
          if (static_cast<Id>(ka.sourceKeyboard) == kid && ka.conditionSwitchId == 0 && !ka.destIsKeyboard)
            ownDivs.insert(static_cast<Id>(ka.destDivision));
        bool shipsNothing = !ownDivs.empty();
        for (const auto& st : proc.stopList())
          if (ownDivs.count(st.divisionId) && st.playable && !st.control) shipsNothing = false;
        if (shipsNothing) {
          std::printf("NET   %s: its divisions (%s) ship no stop to play, a demo's empty manual\n", kb.name.c_str(),
                      names(ownDivs).c_str());
          ++emptyManuals;
          dead = 0;
          deadList.clear();
        }
      }
      deadKeys += dead;
      unsampledAsks += unsampled;
      std::printf("NET keyboard %s (%d keys from %d): reaches %s; keys asking no pipe %d%s%s; pipes asked "
                  "without a sample %d\n",
                  kb.name.c_str(), kb.numKeys, kb.firstMidiNote, names(divs).c_str(), dead,
                  dead > 0 ? " e.g. " : "", deadList.c_str(), unsampled);
      if (redrawn) {
        drawAll();
        blocks(5);
      }

      // ---- the right pipe for each key, rank by rank
      // Within a rank the sample a key sounds moves with the key: a semitone a
      // key. A key whose sample sits off that line by anything but whole
      // octaves (a mixture's break) sounds the wrong note; a rank that sounds
      // on both neighbours of a key and not on it has lost that key (#683).
      std::set<Id> ranksSeen;
      for (const auto& [key, rn] : notesByKey)
        for (const auto& [r, ns] : rn) ranksSeen.insert(r);
      // A rank that sounds one or two notes across many keys is unpitched:
      // key action, blower, a bell or drum. Its pitch does not follow the key.
      const auto unpitched = [&](Id r) {
        if (const auto it = m.ranks.find(r); it != m.ranks.end() && (it->second.isNoise || it->second.noiseEffect))
          return true;
        std::set<int> notes;
        int keys = 0;
        for (const auto& [key, rn] : notesByKey)
          if (const auto jt = rn.find(r); jt != rn.end()) {
            ++keys;
            notes.insert(jt->second.begin(), jt->second.end());
          }
        if (keys >= 4 && notes.size() <= 2) return true;
        // Or scattered: noise samples dealt out over the keys (Large Dutch's
        // key action), on half its keys or more out of line with both
        // neighbours. A rank with a wrong pipe or two stays pitched.
        int keyed = 0, off = 0;
        for (const auto& [key, rn] : notesByKey) {
          const auto jt = rn.find(r);
          if (jt == rn.end()) continue;
          bool fits = false, hasNeighbour = false;
          for (int nb : {key - 1, key + 1}) {
            const auto kt = notesByKey.find(nb);
            if (kt == notesByKey.end()) continue;
            const auto lt = kt->second.find(r);
            if (lt == kt->second.end()) continue;
            hasNeighbour = true;
            for (int a : jt->second)
              for (int b : lt->second)
                if (((a - key) - (b - nb)) % 12 == 0) fits = true;
          }
          if (!hasNeighbour) continue;
          ++keyed;
          if (!fits) ++off;
        }
        if (keyed >= 8 && off * 2 >= keyed) return true;
        // Or shuffled: a pitched rank's notes rise with the key, so going up
        // the keys its sample note falls only at a wrong pipe. A rank whose
        // note falls on a third of the steps or more does not follow the keys
        // (Lutheran Fehervar's pedal key action, 32 noises dealt out).
        {
          int steps = 0, falls = 0, prevKey = -1, prevNote = -1;
          for (const auto& [key, rn] : notesByKey) {
            const auto jt = rn.find(r);
            if (jt == rn.end() || jt->second.empty()) continue;
            const int note = *jt->second.begin() - key;
            if (prevKey == key - 1) {
              ++steps;
              if (note < prevNote && (prevNote - note) % 12 != 0) ++falls;
            }
            prevKey = key;
            prevNote = note;
          }
          if (steps >= 8 && falls * 3 >= steps) return true;
        }
        // Or one sample over a run of keys: a noise recorded once for a group
        // of keys (Dluga Koscielna's key action, note 43 on keys 37 to 44), on
        // half its keys or more the same note as both neighbour keys. A rank
        // sampled every second or third note and repitched stays pitched.
        int shared = 0;
        for (const auto& [key, rn] : notesByKey) {
          const auto jt = rn.find(r);
          if (jt == rn.end()) continue;
          int same = 0;
          for (int nb : {key - 1, key + 1}) {
            const auto kt = notesByKey.find(nb);
            if (kt == notesByKey.end()) continue;
            const auto lt = kt->second.find(r);
            if (lt == kt->second.end()) continue;
            for (int a : jt->second)
              if (lt->second.count(a)) {
                ++same;
                break;
              }
          }
          if (same == 2) ++shared;
        }
        if (keys >= 4 && shared * 2 >= keys) return true;
        // Or several samples a key from one rank: a key action's noises.
        int many = 0;
        for (const auto& [key, rn] : notesByKey)
          if (const auto jt = rn.find(r); jt != rn.end() && jt->second.size() > 1) ++many;
        return keys >= 4 && many * 4 >= keys;
      };
      // The key actions from this keyboard that carry a key: a window of keys
      // each, or all of them.
      const auto carrying = [&](int key) {
        std::set<size_t> c;
        for (size_t i = 0; i < m.keyActions.size(); ++i) {
          const auto& ka = m.keyActions[i];
          if (static_cast<Id>(ka.sourceKeyboard) != kid) continue;
          if (ka.numKeys == 0 || (key >= ka.firstSourceNote && key < ka.firstSourceNote + ka.numKeys)) c.insert(i);
        }
        return c;
      };
      const auto leftOut = [&](int key, int neighbour) {
        const auto here = carrying(key), there = carrying(neighbour);
        return !std::includes(here.begin(), here.end(), there.begin(), there.end());
      };
      for (Id r : ranksSeen) {
        if (unpitched(r)) continue;
        const auto rankName = [&] {
          const auto it = m.ranks.find(r);
          return it != m.ranks.end() ? it->second.name : std::to_string(r);
        }();
        const auto offsets = [&](int key) {
          std::set<int> o;
          const auto it = notesByKey.find(key);
          if (it == notesByKey.end()) return o;
          const auto jt = it->second.find(r);
          if (jt == it->second.end()) return o;
          for (int n : jt->second) o.insert(n - key);
          return o;
        };
        for (const auto& [key, rn] : notesByKey) {
          const auto here = offsets(key), below = offsets(key - 1), above = offsets(key + 1);
          if (here.empty()) {
            // A key the definition's own key actions leave out, where they
            // carry both neighbours (Norrfjarden's couplers skip the split
            // keys of its subsemitone manuals): as designed.
            // The set's own hole: no pipe for that note in the rank at all
            // (a GrandOrgue DUMMY, a pipe the recording left out).
            const auto holds = [&](int note) {
              const auto it = m.ranks.find(r);
              if (it == m.ranks.end()) return false;
              for (const auto& pp : it->second.pipes)
                if (pp.midiNote == note) return true;
              return false;
            };
            const bool setHole = !below.empty() && !holds(key + *below.begin());
            if (!below.empty() && !above.empty() && setHole) {
              ++rankHoles;
              if (rankHoles <= 5)
                std::printf("NET   %s, key %d: rank %s has no pipe for it in the definition\n", kb.name.c_str(), key,
                            rankName.c_str());
            } else if (!below.empty() && !above.empty() && !(leftOut(key, key - 1) && leftOut(key, key + 1)) &&
                       !gateFor(kid, key).second.count(r)) {
              ++rankGaps;
              if (rankGaps <= 20)
                std::printf("NET   rank gap: %s, key %d sounds nothing of rank %s, both neighbours do  <-- RANK GAP\n",
                            kb.name.c_str(), key, rankName.c_str());
            }
            continue;
          }
          const auto fits = [](int o, const std::set<int>& ref) {
            for (int x : ref)
              if ((o - x) % 12 == 0) return true;
            return false;
          };
          for (int o : here) {
            const bool okBelow = below.empty() || fits(o, below);
            const bool okAbove = above.empty() || fits(o, above);
            if (below.empty() && above.empty()) continue;
            if (!okBelow && !okAbove) {
              ++wrongPitch;
              if (wrongPitch <= 20)
                std::printf("NET   wrong pitch: %s, key %d sounds sample note %d of rank %s (neighbours at %+d)  "
                            "<-- WRONG PITCH\n",
                            kb.name.c_str(), key, key + o, rankName.c_str(),
                            below.empty() ? *above.begin() : *below.begin());
            }
          }
        }
      }
    }

    // ---- every coupler, one at a time, on the middle key of its source
    int silentCouplers = 0, tested = 0, emptyTargets = 0, coveredCouplers = 0;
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
      bool adds = on.pipes.size() > off.pipes.size();
      // Silent with the other couplers as loaded: another one already
      // reaching the same pipes (a melody coupler beside its unison) hides
      // it. Pressed again with every other switched key action out, it must
      // add something of its own.
      // A source keyboard no player presses (an internal coupling manual such
      // as Oloron's Accoupleur, fed by the manuals) is reached through the
      // keyboards a player does press: tried from each of them.
      bool coveredByOthers = false, needsOthers = false;
      Id playedFrom = 0;
      if (!adds) {
        const auto addsFrom = [&](Id entry) {
          setCondition(ka.conditionSwitchId, !ka.conditionWhenEngaged);
          const Asked o = press(entry, note);
          setCondition(ka.conditionSwitchId, ka.conditionWhenEngaged);
          const Asked n = press(entry, note);
          setCondition(ka.conditionSwitchId, !ka.conditionWhenEngaged);
          return n.pipes.size() > o.pipes.size();
        };
        std::vector<Id> entries{kb};
        for (const auto& [k, sounds] : keyboardSounds)
          if (sounds && k != kb) entries.push_back(k);
        for (Id e : entries)
          if (e != kb && addsFrom(e)) {
            adds = true;
            playedFrom = e;
            break;
          }
        if (!adds) {
          std::vector<std::pair<Id, bool>> others;
          for (const auto& other : m.keyActions)
            if (other.conditionSwitchId != 0 && other.conditionSwitchId != ka.conditionSwitchId)
              others.emplace_back(other.conditionSwitchId, proc.switchEngaged(other.conditionSwitchId));
          for (const auto& other : m.keyActions)
            if (other.conditionSwitchId != 0 && other.conditionSwitchId != ka.conditionSwitchId)
              setCondition(other.conditionSwitchId, !other.conditionWhenEngaged);
          for (Id e : entries)
            if (addsFrom(e)) {
              adds = coveredByOthers = true;
              if (e != kb) playedFrom = e;
              break;
            }
          // Or a coupler on a coupling manual, heard only once one of the
          // manual's couplers into a division is drawn (Oloron's Octave
          // Grave on the Accoupleur): every other switched key action in.
          if (!adds) {
            for (const auto& other : m.keyActions)
              if (other.conditionSwitchId != 0 && other.conditionSwitchId != ka.conditionSwitchId)
                setCondition(other.conditionSwitchId, other.conditionWhenEngaged);
            for (Id e : entries)
              if (addsFrom(e)) {
                adds = needsOthers = true;
                if (e != kb) playedFrom = e;
                break;
              }
          }
          for (const auto& [sw, was] : others)
            if (proc.switchEngaged(sw) != was) setCondition(sw, was);
        }
      }
      if (coveredByOthers || needsOthers) ++coveredCouplers;
      // A coupler into a division with nothing shipped to play (a demo's
      // missing stops) has nothing to add: noted, not flagged.
      bool targetEmpty = !ka.destIsKeyboard;
      if (targetEmpty)
        for (const auto& st : proc.stopList())
          if (st.divisionId == static_cast<Id>(ka.destDivision) && st.playable && !st.control) targetEmpty = false;
      // A coupler onto a keyboard that reaches no division of its own, all
      // stops drawn: a demo's manual shipped without its stops.
      // A keyboard no player presses (St Maximin's fifth, behind a demo's
      // empty fourth manual) is pressed here directly at the note it gets.
      if (ka.destIsKeyboard) {
        const auto ks = keyboardSounds.find(static_cast<Id>(ka.destKeyboard));
        if (ks != keyboardSounds.end())
          targetEmpty = !ks->second;
        else if (!adds)
          targetEmpty = press(static_cast<Id>(ka.destKeyboard), note + ka.midiIncrement).pipes.empty();
      }
      if (!adds && targetEmpty) ++emptyTargets;
      const bool resets = after.pipes == off.pipes;
      const std::string dest = ka.destIsKeyboard
                                   ? "keyboard " + (m.keyboards.count(static_cast<Id>(ka.destKeyboard)) ? m.keyboards.at(static_cast<Id>(ka.destKeyboard)).name : std::to_string(ka.destKeyboard))
                                                 : "division " + names(std::set<Id>{static_cast<Id>(ka.destDivision)});
      const std::string fromNote =
          playedFrom != 0 ? "  (adds when played from " + m.keyboards.at(playedFrom).name + ")" : "";
      std::printf("NET coupler %s: keyboard %s to %s%s, key %d: pipes %zu off, %zu on (+%s)%s%s%s%s%s\n",
                  switchName(ka.conditionSwitchId).c_str(), keyboard.name.c_str(), dest.c_str(),
                  ka.midiIncrement != 0 ? (" at " + std::to_string(ka.midiIncrement)).c_str() : "", note,
                  off.pipes.size(), on.pipes.size(), names(gained).c_str(), fromNote.c_str(),
                  coveredByOthers ? "  (adds its own with the other couplers off; the others reach the same pipes)"
                  : needsOthers   ? "  (adds with the other couplers on: a coupler of a coupling manual)"
                                  : "",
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

    // ---- every stop on its own, drawn the way a player draws it
    // Through its knob, so every switch, linkage and pallet between the knob
    // and the pipes is on the way. Drawn alone, a stop's own ranks sound on
    // some key; pushed in, none of them does. A stop lit and silent, one that
    // sounds another stop's ranks, or one that keeps sounding once retired
    // breaks one of these, whatever the wiring that caused it.
    const auto stops = proc.stopList();
    const auto retireAll = [&] {
      for (const auto& s : stops) {
        if (const Id knob = proc.stopKnobFor(s.stopId); knob != 0) proc.setSwitchEngaged(knob, false);
        proc.setStopEngaged(s.stopId, false);
      }
      blocks(10);
    };
    const auto isNoise = [&](Id r) {
      const auto it = m.ranks.find(r);
      return it != m.ranks.end() && (it->second.isNoise || it->second.noiseEffect);
    };
    // The keys tried for a stop: low, middle and high on each keyboard.
    std::vector<std::pair<Id, int>> tryKeys;
    for (const auto& [kid, kb] : m.keyboards) {
      if (!kb.accessibleForInput) continue;
      const auto [first, count] = keyRange(kid, kb);
      for (int k : {first + 5, first + count / 2, first + count - 6})
        if (k >= first && k < first + count) tryKeys.emplace_back(kid, k);
    }
    // Every key of every keyboard, for a stop the three keys missed: a
    // short-compass or single-pipe stop.
    std::vector<std::pair<Id, int>> allKeys;
    for (const auto& [kid, kb] : m.keyboards) {
      if (!kb.accessibleForInput) continue;
      const auto [first, count] = keyRange(kid, kb);
      for (int k = first; k < first + count; ++k) allKeys.emplace_back(kid, k);
    }
    // The stops each rank belongs to: a rank sounds rightly while one of them is drawn.
    std::map<Id, std::set<Id>> stopsOfRank;
    for (const auto& [sid, stp] : m.stops) {
      for (const auto& sr : stp.ranks) {
        stopsOfRank[sr.rankId].insert(sid);
        if (sr.alternateRankId != 0) stopsOfRank[sr.alternateRankId].insert(sid);
      }
      for (Id r : stp.palletRanks) stopsOfRank[r].insert(sid);
    }
    const auto ownerDrawn = [&](Id r) {
      const auto it = stopsOfRank.find(r);
      if (it == stopsOfRank.end()) return false;
      for (Id sid : it->second)
        if (proc.stopEngaged(sid)) return true;
      return false;
    };
    int alternatesTested = 0, alternatesWrong = 0, stopsGated = 0, stopsEffect = 0;
    std::set<Id> effectKnobs;
    for (const auto& ka : m.keyActions)
      if (ka.conditionSwitchId != 0) effectKnobs.insert(proc.playerSwitchFor(ka.conditionSwitchId));
    for (const auto& [did, div] : m.divisions)
      for (const auto& ka : div.keyActions)
        if (ka.conditionSwitchId != 0) effectKnobs.insert(proc.playerSwitchFor(ka.conditionSwitchId));
    for (const auto& [tid, t] : m.tremulants)
      if (t.controllingSwitchId != 0) effectKnobs.insert(proc.playerSwitchFor(t.controllingSwitchId));
    const auto latching = [&](Id sw) {
      const auto it = m.switches.find(sw);
      return it != m.switches.end() && it->second.latching;
    };
    int stopsTested = 0, stopsSilent = 0, stopsForeign = 0, stopsStuck = 0, knobsDead = 0;
    retireAll();
    int stopsLocked = 0;
    for (const auto& s : stops) {
      if (!s.playable || s.control) continue;
      const auto st = m.stops.find(s.stopId);
      if (st == m.stops.end()) continue;
      // A demo's locked stop (Chorzow's Pedal 16' and 8' stops): held in on
      // purpose, it draws nothing.
      if (proc.stopLocked(s.stopId)) {
        ++stopsLocked;
        continue;
      }
      // A rank the stop's own switch plays (a drawstop's clicks, a blower that
      // runs while drawn: Klais-Ziegler's Blower) sounds on no key.
      std::set<Id> own;
      for (const auto& sr : st->second.ranks) {
        if (sr.actionType == mp::StopRankEntry::kStopSwitch) continue;
        own.insert(sr.rankId);
        if (sr.alternateRankId != 0) own.insert(sr.alternateRankId);  // a tremulant take
      }
      for (Id r : st->second.palletRanks) own.insert(r);
      if (own.empty() || std::all_of(own.begin(), own.end(), isNoise)) continue;
      // A stop whose own ranks hold no pipe at all: a demo that ships the
      // knob and not the pipework (Chorzow's Pedal 16' and 8' stops). Its
      // pallet ranks, the key action's noise, are no pipework of its own.
      std::set<Id> speaking;
      for (const auto& sr : st->second.ranks)
        if (sr.actionType != mp::StopRankEntry::kStopSwitch) speaking.insert(sr.rankId);
      if (!speaking.empty() && std::all_of(speaking.begin(), speaking.end(), [&](Id r) {
            const auto it = m.ranks.find(r);
            return it == m.ranks.end() || it->second.pipes.empty();
          })) {
        ++stopsLocked;
        continue;
      }
      // A stop whose ranks hold one or two pipes that no key sounds: a blower,
      // a tremulant's noise, a swell box's bang. Its switch plays it, not a key.
      const auto offKeysUnpitched = [&](Id r) {
        if (heardOnKeys.count(r)) return false;
        const auto it = m.ranks.find(r);
        if (it == m.ranks.end()) return true;
        std::set<int> notes;
        for (const auto& pp : it->second.pipes) notes.insert(pp.midiNote);
        return notes.size() <= 2;
      };
      if (std::all_of(own.begin(), own.end(), offKeysUnpitched)) continue;
      // A stop on a coupler's or a tremulant's own knob: that knob's noise.
      if (st->second.controllingSwitchId != 0 &&
          effectKnobs.count(proc.playerSwitchFor(st->second.controllingSwitchId))) {
        ++stopsEffect;
        continue;
      }
      ++stopsTested;
      const Id knob = proc.stopKnobFor(s.stopId);
      if (knob != 0) proc.setSwitchEngaged(knob, true); else proc.setStopEngaged(s.stopId, true);
      blocks(10);
      // A stop gated by more than its knob (a tremmed take that draws only
      // with its tremulant, a stop that needs the wind): each switch the
      // wiring feeds it from, moved in turn, until the stop draws.
      std::vector<std::pair<Id, bool>> gatesMoved;
      if (!proc.stopEngaged(s.stopId) && st->second.controllingSwitchId != 0) {
        std::set<Id> seen{st->second.controllingSwitchId}, gates;
        std::vector<std::pair<Id, int>> todo{{st->second.controllingSwitchId, 0}};
        while (!todo.empty()) {
          const auto [id, depth] = todo.back();
          todo.pop_back();
          for (const auto& l : m.switchLinkages) {
            if (l.destSwitchId != id) continue;
            for (Id up : {l.sourceSwitchId, l.conditionSwitchId}) {
              if (up == 0 || up == knob || !seen.insert(up).second) continue;
              if (proc.playerSwitchFor(up) == up && latching(up)) gates.insert(up);
              if (depth < 4) todo.push_back({up, depth + 1});
            }
          }
        }
        for (Id g : gates) {
          if (proc.stopEngaged(s.stopId)) break;
          const bool was = proc.switchEngaged(g);
          setCondition(g, !was);
          blocks(10);
          if (proc.stopEngaged(s.stopId)) gatesMoved.emplace_back(g, was);
          else setCondition(g, was);
        }
        if (!gatesMoved.empty()) {
          std::string list;
          for (const auto& [g, was] : gatesMoved)
            list += (list.empty() ? "" : ", ") + switchName(g) + (was ? " off" : " on");
          ++stopsGated;
          if (stopsGated <= 5) std::printf("NET   stop %s: draws with %s as well as its knob\n", s.name.c_str(), list.c_str());
        }
      }
      if (!proc.stopEngaged(s.stopId)) {
        ++knobsDead;
        std::printf("NET   stop %s: its knob %lld engaged and the stop is not drawn  <-- KNOB DOES NOT DRAW\n",
                    s.name.c_str(), static_cast<long long>(knob));
      }
      bool sounds = false;
      std::set<Id> foreign;
      std::vector<std::pair<Id, int>> soundingKeys = tryKeys;
      std::map<Id, std::pair<Id, int>> hitKey;  // rank -> the first key it sounded on
      const auto tryOn = [&](const std::vector<std::pair<Id, int>>& keys, bool stopAtFirst) {
        for (const auto& [kid, key] : keys) {
          const Asked a = press(kid, key);
          bool here = false;
          for (Id r : a.ranks) {
            if (own.count(r)) {
              here = true;
              hitKey.emplace(r, std::make_pair(kid, key));
            }
            else if (!isNoise(r) && !ownerDrawn(r)) foreign.insert(r);
          }
          if (here && stopAtFirst) {
            soundingKeys.emplace_back(kid, key);
            sounds = true;
            return;
          }
          sounds = sounds || here;
        }
      };
      tryOn(tryKeys, false);
      if (!sounds) tryOn(allKeys, true);
      if (!sounds) {
        ++stopsSilent;
        std::printf("NET   stop %s: drawn alone, none of its ranks sounds on any keyboard  <-- STOP SILENT\n",
                    s.name.c_str());
        std::string ranks;
        for (Id r : own) {
          const auto it = m.ranks.find(r);
          int sampled = 0;
          if (it != m.ranks.end())
            for (const auto& pp : it->second.pipes)
              for (const auto& l : pp.layers)
                if (!l.attacks.empty()) {
                  ++sampled;
                  break;
                }
          ranks += (ranks.empty() ? "" : ", ") + std::to_string(r) + " (" +
                   std::to_string(it != m.ranks.end() ? it->second.pipes.size() : 0) + " pipes, " +
                   std::to_string(sampled) + " with an attack)";
        }
        std::printf("NET     its ranks: %s; knob %lld %s\n", ranks.c_str(),
                    static_cast<long long>(proc.stopKnobFor(s.stopId)), proc.stopEngaged(s.stopId) ? "drawn" : "in");
      }
      if (!foreign.empty()) {
        ++stopsForeign;
        std::string list;
        for (Id r : foreign) {
          const auto it = m.ranks.find(r);
          list += (list.empty() ? "" : ", ") + (it != m.ranks.end() ? it->second.name : std::to_string(r));
        }
        std::printf("NET   stop %s: drawn alone, ranks of other stops sound too: %s  <-- STOP SOUNDS OTHERS\n",
                    s.name.c_str(), list.c_str());
      }
      // A rank with a second take (a wave tremulant's recording): its switch
      // swaps one for the other on the key, and back.
      for (const auto& sr : st->second.ranks) {
        if (sr.alternateRankId == 0 || sr.alternateSwitchId == 0) continue;
        auto hk = hitKey.find(sr.rankId);
        if (hk == hitKey.end()) hk = hitKey.find(sr.alternateRankId);
        if (hk == hitKey.end()) continue;
        const auto [kid, key] = hk->second;
        const bool was = proc.switchEngaged(sr.alternateSwitchId);
        const auto plays = [&](bool on) {
          setCondition(sr.alternateSwitchId, on);
          blocks(10);
          const Asked a = press(kid, key);
          return std::make_pair(a.ranks.count(sr.rankId) != 0, a.ranks.count(sr.alternateRankId) != 0);
        };
        const auto off = plays(false), on = plays(true), back = plays(false);
        ++alternatesTested;
        const bool right = off.first && !off.second && on.second && !on.first && back == off;
        if (!right && ++alternatesWrong <= 20)
          std::printf("NET   stop %s: rank %s and its take %s under %s: off plays %s, on plays %s, off again %s  "
                      "<-- ALTERNATE WRONG\n",
                      s.name.c_str(), m.ranks.count(sr.rankId) ? m.ranks.at(sr.rankId).name.c_str() : "?",
                      m.ranks.count(sr.alternateRankId) ? m.ranks.at(sr.alternateRankId).name.c_str() : "?",
                      switchName(sr.alternateSwitchId).c_str(),
                      off.first ? (off.second ? "both" : "rank") : (off.second ? "take" : "none"),
                      on.first ? (on.second ? "both" : "rank") : (on.second ? "take" : "none"),
                      back.first ? (back.second ? "both" : "rank") : (back.second ? "take" : "none"));
        setCondition(sr.alternateSwitchId, was);
      }
      if (knob != 0) proc.setSwitchEngaged(knob, false); else proc.setStopEngaged(s.stopId, false);
      blocks(10);
      for (const auto& [g, was] : gatesMoved) setCondition(g, was);
      blocks(10);
      bool still = proc.stopEngaged(s.stopId);
      for (const auto& [kid, key] : soundingKeys) {
        const Asked a = press(kid, key);
        for (Id r : a.ranks)
          if (own.count(r) && !ownerDrawn(r)) still = true;
      }
      if (still) {
        ++stopsStuck;
        std::printf("NET   stop %s: retired, it still sounds or stays drawn  <-- STOP STAYS ON\n", s.name.c_str());
      }
    }

    // ---- every control that moves stops, there and back
    // A crescendo, or any shoe whose positions draw stops, takes the stops
    // the player drew as its starting point: swept to the top and back to
    // where it was, it leaves exactly those drawn. A third of the stops are
    // drawn first, as a player's own registration.
    int controlsTested = 0, controlsLossy = 0;
    const auto drawnSet = [&] {
      std::set<Id> d;
      for (const auto& s : stops)
        if (proc.stopEngaged(s.stopId)) d.insert(s.stopId);
      return d;
    };
    for (const auto& [cid, cc] : m.continuousControls) {
      if (proc.playerControlFor(cid) != cid) continue;
      retireAll();
      int i = 0;
      for (const auto& s : stops)
        if (s.playable && !s.control && i++ % 3 == 0) {
          if (const Id knob = proc.stopKnobFor(s.stopId); knob != 0) proc.setSwitchEngaged(knob, true);
          else proc.setStopEngaged(s.stopId, true);
        }
      blocks(10);
      const int start = proc.continuousControlValue(cid);
      const auto before = drawnSet();
      bool moved = false;
      for (int v = start; v <= 127; v += 4) {
        proc.setControlValue(cid, v);
        blocks(2);
        moved = moved || drawnSet() != before;
      }
      proc.setControlValue(cid, 127);
      blocks(2);
      moved = moved || drawnSet() != before;
      for (int v = 127; v >= start; v -= 4) {
        proc.setControlValue(cid, v);
        blocks(2);
      }
      proc.setControlValue(cid, start);
      blocks(10);
      if (!moved) continue;  // a shoe that draws nothing: an expression pedal
      ++controlsTested;
      const auto after = drawnSet();
      if (after != before) {
        ++controlsLossy;
        std::string lost, gained;
        for (Id s : before)
          if (!after.count(s)) lost += (lost.empty() ? "" : ", ") + m.stops.at(s).name;
        for (Id s : after)
          if (!before.count(s)) gained += (gained.empty() ? "" : ", ") + m.stops.at(s).name;
        std::printf("NET   control %lld: up and back, the registration changed; lost: %s; gained: %s  "
                    "<-- CONTROL NOT UNDONE\n",
                    static_cast<long long>(cid), lost.empty() ? "none" : lost.c_str(),
                    gained.empty() ? "none" : gained.c_str());
      }
    }
    retireAll();

    // ---- every switch the player touches, moved and moved back
    // What the definition promises of its wiring, whatever the route:
    // - a plain follow wire (1/2, 4/7, or 7/4 inverted), ungated, from a
    //   latching switch, leaves its destination as its source says once the
    //   move has settled, OR-ed with the other follow wires into it;
    // - an exclusive group holds one member at most;
    // - a latching switch moved and moved back leaves every switch where it
    //   was, outside the groups, toggles and push-in wires that by design
    //   keep what they did.
    const auto engages = [](int a) { return a == 1 || a == 4; };
    const auto disengages = [](int a) { return a == 2 || a == 7; };
    std::map<Id, std::vector<const mp::SwitchLinkage*>> wiresInto;
    std::set<Id> keepsWhatItDid;  // destinations of a toggle or of a push-in wire
    // A control's stage switch follows the control, and a control may move
    // on its own (a wind model, a pipe-coupling level): not the move's to undo.
    for (const auto& st : m.controlStageSwitches) keepsWhatItDid.insert(st.controlledSwitchId);
    for (const auto& l : m.switchLinkages) {
      wiresInto[l.destSwitchId].push_back(&l);
      if (l.engageAction == 3 || l.engageAction == 2 || l.engageAction == 7 || !latching(l.sourceSwitchId) ||
          l.conditionSwitchId != 0)
        keepsWhatItDid.insert(l.destSwitchId);
    }
    std::map<Id, size_t> groupOf;
    for (size_t g = 0; g < m.exclusiveGroups.size(); ++g)
      for (Id id : m.exclusiveGroups[g]) groupOf.emplace(id, g);
    // Destinations whose every wire is a plain, ungated follow from a latching switch.
    std::set<Id> followers;
    for (const auto& [dest, wires] : wiresInto) {
      bool plain = !groupOf.count(dest);
      for (const auto* l : wires) {
        const bool follow = engages(l->engageAction) && disengages(l->disengageAction);
        const bool invert = disengages(l->engageAction) && engages(l->disengageAction) && l->engageAction == 7;
        plain = plain && (follow || invert) && l->conditionSwitchId == 0 && latching(l->sourceSwitchId);
      }
      if (plain) followers.insert(dest);
    }
    const auto snapshot = [&] {
      std::map<Id, bool> st;
      for (const auto& [id, sw] : m.switches) st[id] = proc.switchEngaged(id);
      return st;
    };
    // The state once nothing moves for half a second: a delay node, a
    // timed relay, lands after its time (up to 4 s).
    // A switch that moves on its own (Munich's RandomGen, a random generator
    // for the wind) never settles: found first, watched for 3 s with nothing
    // touched, and left out of the wait and of every undo check.
    std::set<Id> restless;
    const auto sameBut = [&](const std::map<Id, bool>& a, const std::map<Id, bool>& b) {
      for (const auto& [id, on] : a)
        if (!restless.count(id) && b.at(id) != on) return false;
      return true;
    };
    {
      auto st = snapshot();
      for (int i = 0; i < 30; ++i) {
        blocks(19);
        auto next = snapshot();
        for (const auto& [id, on] : next)
          if (st.at(id) != on) restless.insert(id);
        st = std::move(next);
      }
    }
    const auto settled = [&] {
      auto st = snapshot();
      for (int i = 0, still = 0; i < 40 && still < 5; ++i) {
        blocks(19);  // 0.1 s
        auto next = snapshot();
        still = sameBut(next, st) ? still + 1 : 0;
        st = std::move(next);
      }
      return st;
    };
    // The switches a player moves: on the console, latching, their own player switch.
    std::vector<Id> touched;
    for (const auto& [id, sw] : m.switches)
      if (sw.latching && sw.clickable && sw.dispInstanceId != 0 && proc.playerSwitchFor(id) == id)
        touched.push_back(id);
    if (touched.empty())  // a definition with no console drawn: the switches no wire drives
      for (const auto& [id, sw] : m.switches)
        if (sw.latching && !wiresInto.count(id) && proc.playerSwitchFor(id) == id) touched.push_back(id);
    int movesTried = 0, followsWrong = 0, groupsBroken = 0, movesNotUndone = 0, followsHeld = 0;
    // A demo's stop with no pipes is held in, whatever its wiring says: its
    // switch stays off so a tutti or a crescendo cannot draw a silent stop.
    std::set<Id> heldIn;
    for (const auto& [sid, stp] : m.stops)
      if (proc.stopLocked(sid) && stp.controllingSwitchId != 0) heldIn.insert(stp.controllingSwitchId);
    const auto checkSettled = [&](Id moved, bool to, const std::map<Id, bool>& before, const std::map<Id, bool>& now) {
      std::set<Id> changed;
      for (const auto& [id, on] : now)
        if (before.at(id) != on) changed.insert(id);
      for (Id dest : followers) {
        const auto& wires = wiresInto.at(dest);
        bool touchedHere = false, want = false;
        for (const auto* l : wires) {
          touchedHere = touchedHere || changed.count(l->sourceSwitchId);
          const bool fires = now.at(l->sourceSwitchId) == l->sourceWhenEngaged;
          want = want || engages(fires ? l->engageAction : l->disengageAction);
        }
        if (!touchedHere || dest == moved || now.at(dest) == want) continue;
        if (want && heldIn.count(dest)) {
          ++followsHeld;
          continue;
        }
        if (++followsWrong <= 20) {
          std::string from;
          for (const auto* l : wires)
            from += (from.empty() ? "" : ", ") + switchName(l->sourceSwitchId) + (now.at(l->sourceSwitchId) ? " on" : " off");
          std::printf("NET   %s %s: %s is %s, its wires (%s) say %s  <-- FOLLOW WRONG\n", switchName(moved).c_str(),
                      to ? "engaged" : "released", switchName(dest).c_str(), now.at(dest) ? "on" : "off",
                      from.c_str(), want ? "on" : "off");
        }
      }
      for (const auto& group : m.exclusiveGroups) {
        int on = 0;
        for (Id id : group)
          if (now.count(id) && now.at(id)) ++on;
        if (on > 1 && ++groupsBroken <= 20)
          std::printf("NET   %s %s: %d members of the exclusive group of %s are on  <-- GROUP BROKEN\n",
                      switchName(moved).c_str(), to ? "engaged" : "released", on, switchName(group.front()).c_str());
      }
    };
    for (Id sw : touched) {
      const auto start = settled();
      const bool was = start.at(sw);
      proc.setSwitchEngaged(sw, !was);
      const auto moved = settled();
      checkSettled(sw, !was, start, moved);
      proc.setSwitchEngaged(sw, was);
      const auto back = settled();
      checkSettled(sw, was, moved, back);
      ++movesTried;
      if (groupOf.count(sw)) continue;
      // A switch left changed is watched once more with nothing touched: one
      // that changes then is restless too (one slower than the first watch).
      const auto leftChanged = [&] {
        std::vector<Id> ids;
        for (const auto& [id, on] : back)
          if (start.at(id) != on && !keepsWhatItDid.count(id) && !groupOf.count(id) && !restless.count(id))
            ids.push_back(id);
        return ids;
      };
      if (!leftChanged().empty()) {
        auto before = settled();
        for (int i = 0; i < 10; ++i) {
          const auto later = settled();
          for (const auto& [id, on] : later)
            if (before.count(id) && before.at(id) != on) restless.insert(id);
          before = later;
        }
      }
      std::string diff;
      int n = 0;
      for (Id id : leftChanged())
        if (n++ < 6) diff += (diff.empty() ? "" : ", ") + switchName(id) + (back.at(id) ? " now on" : " now off");
      if (n > 0) {
        ++movesNotUndone;
        if (movesNotUndone <= 20)
          std::printf("NET   %s moved and moved back: %d switches left changed: %s  <-- MOVE NOT UNDONE\n",
                      switchName(sw).c_str(), n, diff.c_str());
        for (const auto& [id, on] : start)
          if (proc.switchEngaged(id) != on) proc.setSwitchEngaged(id, on);
        blocks(3);
      }
    }
    std::printf("NET switches: %d moved and moved back, %d follow wires wrong, %d exclusive groups broken, %d moves "
                "not undone (%zu follower switches checked; %d follows of a demo's held-in stop; %zu switches moving on their own)\n",
                movesTried, followsWrong, groupsBroken, movesNotUndone, followers.size(), followsHeld, restless.size());
    // ---- every combination the definition ships, recalled from its piston
    // Each element's switch set opposite first, so recall has to move it:
    // after the press it holds the stored state (flipped where the element
    // says), within what the piston may engage or disengage, and nothing
    // outside its elements moves but what their wires and groups drive.
    // What a switch can move: the wires it drives or gates, the control
    // linkages it gates, and through those controls their stage switches (a
    // stop's delay node, a crescendo's steps).
    using Node = std::pair<char, Id>;  // 's' switch, 'c' control
    std::map<Node, std::set<Node>> edges;
    for (const auto& l : m.switchLinkages) {
      edges[{'s', l.sourceSwitchId}].insert({'s', l.destSwitchId});
      if (l.conditionSwitchId != 0) edges[{'s', l.conditionSwitchId}].insert({'s', l.destSwitchId});
    }
    for (const auto& l : m.controlLinkages) {
      edges[{'c', l.sourceControlId}].insert({'c', l.destControlId});
      if (l.conditionSwitchId != 0) edges[{'s', l.conditionSwitchId}].insert({'c', l.destControlId});
    }
    for (const auto& st : m.controlStageSwitches) edges[{'c', st.controlId}].insert({'s', st.controlledSwitchId});
    for (const auto& g : m.exclusiveGroups)
      for (Id a : g)
        for (Id b : g)
          if (a != b) edges[{'s', a}].insert({'s', b});
    const auto reachedFrom = [&](const std::set<Id>& roots) {
      std::set<Node> seen;
      std::vector<Node> todo;
      for (Id r : roots)
        if (seen.insert({'s', r}).second) todo.push_back({'s', r});
      while (!todo.empty()) {
        const Node n = todo.back();
        todo.pop_back();
        if (const auto it = edges.find(n); it != edges.end())
          for (const Node& x : it->second)
            if (seen.insert(x).second) todo.push_back(x);
      }
      std::set<Id> sw;
      for (const auto& [kind, id] : seen)
        if (kind == 's') sw.insert(id);
      return sw;
    };
    int combosTried = 0, combosWrong = 0, combosStray = 0, combosNoPiston = 0;
    for (const auto& [cid, combo] : m.combinations) {
      if (combo.type == 1 || combo.elements.empty()) continue;  // master capture: no registration
      std::map<Id, bool> want;
      std::map<Id, int> uses;
      for (const auto& e : combo.elements) ++uses[e.controlledSwitchId];
      for (const auto& e : combo.elements) {
        if (uses[e.controlledSwitchId] > 1) continue;
        bool on = e.memorySwitchId != 0 ? proc.switchEngaged(e.memorySwitchId) : e.storedEngaged;
        if (e.invertWhenActivating) on = !on;
        if ((on && !combo.canEngage) || (!on && !combo.canDisengage)) continue;
        want[e.controlledSwitchId] = on;
      }
      if (want.empty()) continue;
      Id piston = 0;
      for (const auto& [id, sw] : m.switches)
        if (proc.combinations().combinationForSwitch(id) == cid) { piston = id; break; }
      if (piston == 0) {  // reached only from the combinations window or a sequencer
        ++combosNoPiston;
        continue;
      }
      for (const auto& [id, on] : want) proc.setSwitchEngaged(id, !on);
      const auto before = settled();
      // A trigger already in (a crescendo's step switch at rest) fires on its
      // next way in: let it out first.
      if (proc.switchEngaged(piston)) {
        proc.setSwitchEngaged(piston, false);
        blocks(3);
      }
      proc.setSwitchEngaged(piston, true);  // pressed, as on the console
      blocks(3);
      if (proc.switchEngaged(piston)) proc.setSwitchEngaged(piston, false);
      const auto after = settled();
      ++combosTried;
      std::string wrong;
      int nWrong = 0;
      for (const auto& [id, on] : want)
        if (after.at(id) != on && nWrong++ < 6)
          wrong += (wrong.empty() ? "" : ", ") + switchName(id) + (on ? " stays off" : " stays on");
      if (nWrong > 0 && ++combosWrong <= 20)
        std::printf("NET   combination %s (type %d%s): %d elements not recalled: %s  <-- COMBINATION NOT RECALLED\n",
                    combo.name.c_str(), combo.type, "", nWrong, wrong.c_str());
      std::set<Id> roots;
      for (const auto& e : combo.elements) {
        roots.insert(e.controlledSwitchId);
        if (e.memorySwitchId != 0) roots.insert(e.memorySwitchId);
      }
      if (piston != 0) roots.insert(piston);
      const auto reach = reachedFrom(roots);
      std::string stray;
      int nStray = 0;
      for (const auto& [id, on] : after)
        if (before.at(id) != on && !reach.count(id) && nStray++ < 6)
          stray += (stray.empty() ? "" : ", ") + switchName(id) + (on ? " on" : " off");
      if (nStray > 0 && ++combosStray <= 20)
        std::printf("NET   combination %s (type %d): %d switches outside its elements moved: %s  <-- COMBINATION "
                    "MOVES OTHERS\n",
                    combo.name.c_str(), combo.type, nStray, stray.c_str());
    }
    std::printf("NET combinations: %d recalled, %d not recalling their elements, %d moving others, %d with no "
                "piston of their own\n",
                combosTried, combosWrong, combosStray, combosNoPiston);
    // ---- every swell box follows the shoe the player moves
    // The shoe that feeds the box's control, closed and then open: the box's
    // own control moves with it, whatever linkages lie between.
    int boxesTested = 0, boxesStuck = 0;
    for (const auto& [eid, box] : m.enclosures) {
      if (box.continuousControlId == 0) continue;
      const Id shoe = proc.playerControlFor(box.continuousControlId);
      if (shoe == 0) continue;
      const int start = proc.continuousControlValue(shoe);
      const auto at = [&](int v) {
        proc.setControlValue(shoe, v);
        blocks(400);  // past a shutter's inertia (about 2 s)
        return proc.continuousControlValue(box.continuousControlId);
      };
      const int closed = at(0), open = at(127);
      at(start);
      ++boxesTested;
      if (closed == open && ++boxesStuck <= 20)
        std::printf("NET   swell box %s: shoe %lld closed and open, the box stays at %d  <-- BOX DOES NOT FOLLOW\n",
                    box.name.c_str(), static_cast<long long>(shoe), closed);
    }
    std::printf("NET swell boxes: %d moved by their shoe, %d not following\n", boxesTested, boxesStuck);
    retireAll();

    std::printf("NET stops: %d locked in the demo or shipped without pipes, left out\n", stopsLocked);
    std::printf("NET stops: %d tested alone, %d silent, %d sounding other stops, %d staying on, %d knobs that "
                "draw nothing, %d drawn with another switch as well, %d coupler or tremulant noises; %d stop-moving controls, %d not undone\n",
                stopsTested, stopsSilent, stopsForeign, stopsStuck, knobsDead, stopsGated, stopsEffect, controlsTested,
                controlsLossy);
    std::printf("NET summary: %d keys pressed, %d ask no pipe (%d empty demo manuals), %d pipe asks without a sample; %d switched key "
                "actions, %d with no effect, %d into divisions with nothing to play, %d heard only beside or without other couplers; %d wrong pitches, %d rank gaps (%d holes in the set, %d keys an option switches off); %d stops "
                "silent, %d sounding others, %d staying on; %d follow wires wrong, %d groups broken, %d moves not "
                "undone, %d controls not undone; %d combinations not recalled, %d moving others; %d of %d "
                "alternate takes wrong; %d swell boxes not following\n",
                keysPressed, deadKeys, emptyManuals, unsampledAsks, tested, silentCouplers, emptyTargets, coveredCouplers, wrongPitch, rankGaps, rankHoles, keysGated,
                stopsSilent, stopsForeign, stopsStuck, followsWrong, groupsBroken, movesNotUndone, controlsLossy,
                combosWrong, combosStray, alternatesWrong, alternatesTested, boxesStuck);
  }
};
static NetworkProbe g_networkProbe;

}  // namespace

#endif
