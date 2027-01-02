#include "PlayerCombinations.h"
#include "ConsoleProfile.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace mp {

Id divisionOfKeyboard(const OrganModel& model, Id keyboard) {
  const auto it = model.keyboards.find(keyboard);
  if (it != model.keyboards.end() && it->second.primaryDivisionHint != 0)
    return it->second.primaryDivisionHint;
  Id lowest = 0;
  for (const auto& [id, div] : model.divisions)
    if ((lowest == 0 || id < lowest) &&
        std::find(div.keyboardIds.begin(), div.keyboardIds.end(), keyboard) != div.keyboardIds.end())
      lowest = id;
  return lowest;
}

// The division a player plays a division from. A set may split one manual's
// pipework over several divisions to wire its ventils: Caen's Grand Orgue is
// "GrandOrgue" and "GrandOrgueAnches", both on the first manual, which names
// the first as its division and the second as its second one. The reeds are
// still the Grand Orgue's, and its divisionals must reach them (#1523). A
// division no keyboard names first, named by exactly one keyboard, is that
// keyboard's own division; any other stays itself.
Id playedDivision(const OrganModel& model, Id div) {
  if (div == 0) return 0;
  for (const auto& [kid, kb] : model.keyboards)
    if (kb.primaryDivisionHint == div) return div;
  const auto it = model.divisions.find(div);
  if (it == model.divisions.end() || it->second.keyboardIds.size() != 1) return div;
  const auto kb = model.keyboards.find(it->second.keyboardIds.front());
  if (kb == model.keyboards.end() || kb->second.primaryDivisionHint == 0) return div;
  return kb->second.primaryDivisionHint;
}

namespace {

// One division when every vote agrees, 0 when they disagree or there are none.
struct Vote {
  Id division = 0;
  bool mixed = false;
  bool any = false;
  void add(Id d) {
    if (!any) {
      division = d;
      any = true;
    } else if (d != division) {
      mixed = true;
    }
  }
  Id result() const { return any && !mixed ? division : 0; }
};

bool mentions(std::string text, const char* word) {
  for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text.find(word) != std::string::npos;
}

// A stop that is really a sound effect: the blower, a motor, a tracker
// noise. Sets model these as ordinary stops more often than through the
// Noise table -- Vasvar's blower is "Stop: Noises: Blower", in a division
// called NOISES, with no Noise row at all -- and a general cancel that
// switched the blower off would be a very bad piston.
bool isEffect(const OrganModel& model, const Stop& stop) {
  if (mentions(stop.name, "noise") || mentions(stop.name, "blower")) return true;
  const auto div = model.divisions.find(stop.divisionId);
  if (div != model.divisions.end() && mentions(div->second.name, "noise")) return true;
  // A stop that sounds only as its knob moves is that knob's click: every rank
  // row works on the stop's own switch and sounds once as it engages or
  // disengages. Bacsfa and the other sets of its builder sound each coupler's
  // and tremulant's movement through a stop of the Pedal worked by the
  // coupler's or tremulant's own switch, so every Pedal divisional switched
  // the Swell tremulant.
  // Only a switch that also works a coupler or a tremulant makes it one
  // (#1658): Sherborne's own stops sound only their knobs too, and play
  // their pipes through the switch network.
  bool clickOnly = !stop.ranks.empty() && stop.controllingSwitchId != 0;
  for (const auto& entry : stop.ranks)
    clickOnly = clickOnly && entry.actionType == StopRankEntry::kStopSwitch &&
                entry.actionEffect != StopRankEntry::kWhileEngaged;
  if (clickOnly) {
    for (const auto& [id, trem] : model.tremulants)
      if (trem.controllingSwitchId == stop.controllingSwitchId) return true;
    for (const auto& action : model.keyActions)
      if (action.conditionSwitchId == stop.controllingSwitchId) return true;
    for (const auto& [id, division] : model.divisions)
      for (const auto& action : division.keyActions)
        if (action.conditionSwitchId == stop.controllingSwitchId) return true;
  }
  bool anyRank = false;
  for (const auto& entry : stop.ranks) {
    const auto rit = model.ranks.find(entry.rankId);
    if (rit == model.ranks.end()) continue;
    if (!rit->second.isNoise) return false;
    anyRank = true;
  }
  return anyRank;  // every rank it sounds is a noise
}

} // namespace

std::string PlayerCombinations::keyOf(const Element& e) {
  return (e.kind == ElementKind::Stop ? "s" : "w") + std::to_string(e.id);
}

std::vector<PlayerCombinations::Selector> PlayerCombinations::selectors(const OrganModel& model,
                                                                         const std::function<Id(Id)>& playerSwitch) {
  auto player = [&](Id sw) { return playerSwitch ? playerSwitch(sw) : sw; };
  const auto links = readableSwitchLinkages(model.switchLinkages);
  // The switches that work a stop: its own, and those that hold it by a plain
  // wire, a few steps back.
  std::unordered_map<Id, Id> works;
  std::unordered_set<Id> knobs;
  for (const auto& [id, stop] : model.stops) {
    if (stop.controllingSwitchId == 0 || isEffect(model, stop)) continue;
    // Of several on one switch the lowest, on every system.
    const auto [at, first] = works.emplace(stop.controllingSwitchId, id);
    if (!first) at->second = std::min(at->second, id);
    knobs.insert(stop.controllingSwitchId);
    knobs.insert(player(stop.controllingSwitchId));
  }
  for (int step = 0; step < 3; ++step) {
    std::vector<std::pair<Id, Id>> more;
    for (const auto& l : links)
      if (l.conditionSwitchId == 0 && l.sourceWhenEngaged && l.engageAction == 1 && l.disengageAction == 2)
        if (const auto d = works.find(l.destSwitchId); d != works.end() && works.count(l.sourceSwitchId) == 0)
          more.emplace_back(l.sourceSwitchId, d->second);
    for (const auto& m : more) works.insert(m);
  }
  struct Seen {
    std::set<Id> on, off;
  };
  std::map<Id, Seen> seen;
  for (const auto& l : links) {
    if (l.conditionSwitchId == 0 || l.conditionSwitchId == l.sourceSwitchId) continue;
    const auto d = works.find(l.destSwitchId);
    if (d == works.end()) continue;
    (l.conditionWhenEngaged ? seen[l.conditionSwitchId].on : seen[l.conditionSwitchId].off).insert(d->second);
    (l.sourceWhenEngaged ? seen[l.sourceSwitchId].on : seen[l.sourceSwitchId].off).insert(d->second);
  }
  std::set<Id> stored;
  for (const auto& [id, c] : model.combinations) {
    if (c.isCancel() || !(c.type == 2 || (c.type > 100 && c.type < 200))) continue;
    for (const auto& e : c.elements) stored.insert(e.capturedSwitchId != 0 ? e.capturedSwitchId : e.controlledSwitchId);
  }
  std::vector<Selector> out;
  std::unordered_set<Id> taken;
  for (const auto& [raw, s] : seen) {
    const Id sw = player(raw);
    if (knobs.count(raw) != 0 || knobs.count(sw) != 0) continue;
    const auto it = model.switches.find(sw);
    if (it == model.switches.end() || !it->second.latching || it->second.dispInstanceId == 0 ||
        !(it->second.clickable || it->second.accessibleForInput))
      continue;
    if (mentions(it->second.name, "blower") || mentions(it->second.name, "noise")) continue;
    if (!taken.insert(sw).second) continue;
    std::set<Id> all = s.on;
    all.insert(s.off.begin(), s.off.end());
    Selector e;
    e.switchId = sw;
    e.stopId = *all.begin();
    e.stops = static_cast<int>(all.size());
    e.both = !s.on.empty() && !s.off.empty();
    e.stored = stored.count(sw) != 0 || stored.count(raw) != 0;
    out.push_back(e);
  }
  return out;
}

std::vector<PlayerCombinations::Element> PlayerCombinations::collect(
    const OrganModel& model, const std::function<Id(Id)>& playerSwitch,
    const std::function<bool(const Element&)>& onConsole) {
  auto player = [&](Id sw) { return playerSwitch ? playerSwitch(sw) : sw; };
  std::vector<Element> out;

  // Switches that are something other than registration, and must never be
  // captured or cancelled as though they were: the stops' own switches (the
  // stop is registered as a stop), pistons and the setter.
  std::unordered_set<Id> notRegistration;
  std::unordered_set<int> pistonCodes{12};  // 12 is the setter
  for (const auto& [id, combo] : model.combinations) {
    if (combo.activatingSwitchId != 0) notRegistration.insert(combo.activatingSwitchId);
    // A piston the definition gives no type code carries its switch's number
    // as its type, and that number is no assignment code: Ashton's pistons
    // are switches 1402 to 1449, and the Solo's "4. octave" and "4. sub
    // octave" knobs are assigned 1422 and 1420, so they were taken for
    // pistons and left out of every capture and cancel (#591). The switch
    // itself is excluded above.
    if (combo.type > 0 && combo.type != static_cast<int>(combo.activatingSwitchId))
      pistonCodes.insert(combo.type);
  }
  for (const auto& [sid, sw] : model.switches)
    if (sw.asgnCode > 0 && pistonCodes.count(sw.asgnCode) != 0) notRegistration.insert(sid);

  // A stop worked from a blower switch is that division's wind (#256):
  // Clarendon's Antiphonal Trumpet stands on "Blower: Antiphonal Wind",
  // which the organ's own combinations never store, and cancelling it left
  // every drawstop that couples the trumpet silent with no knob to restore it.
  auto onBlower = [&](const Stop& stop) {
    if (stop.controllingSwitchId == 0) return false;
    for (Id sw : {stop.controllingSwitchId, player(stop.controllingSwitchId)}) {
      const auto it = model.switches.find(sw);
      if (it != model.switches.end() && mentions(it->second.name, "blower")) return true;
    }
    return false;
  };

  // The stops' own switches. A stop that sounds only a knob's own action is
  // that knob's noise, and the knob stays what it is: Cheltenham sounds each
  // coupler's movement through a stop in its noises division, worked by the
  // very switch the coupler's key action waits on, and every coupler was left
  // out of the combinations (#591). A blower or a motor is the machine itself,
  // and stays out.
  for (const auto& [id, stop] : model.stops) {
    if (stop.controllingSwitchId == 0) continue;
    const bool machine =
        mentions(stop.name, "blower") || mentions(stop.name, "motor") || onBlower(stop);
    if (isEffect(model, stop) && !machine) continue;
    notRegistration.insert(stop.controllingSwitchId);
    notRegistration.insert(player(stop.controllingSwitchId));
  }

  // A registration holds only what a player can move (#1218): a switch no
  // click, no MIDI and no picture reaches is the organ's own wiring.
  // Alessandria routes its fifth division through a stop of that kind,
  // "GO Tuba 8'" on the hidden "NoiseSwitch"; the first general cancel
  // pushed it in, and on a blower started by hand that took the blower
  // with it.
  auto playerCanMove = [&](Id sw) {
    const auto it = model.switches.find(sw);
    return it != model.switches.end() &&
           (it->second.clickable || it->second.accessibleForInput || it->second.dispInstanceId != 0);
  };
  auto moved = [&](const Stop& stop) {
    return playerCanMove(stop.controllingSwitchId) || playerCanMove(player(stop.controllingSwitchId));
  };

  // Stops, in the stop list's order.
  std::vector<std::pair<Id, Id>> stops;  // (division, stop)
  for (const auto& [id, stop] : model.stops)
    if (!isEffect(model, stop) && !onBlower(stop) && (stop.controllingSwitchId == 0 || moved(stop)))
      stops.emplace_back(playedDivision(model, stop.divisionId), id);
  std::sort(stops.begin(), stops.end());
  auto cancelStateOf = [&](Id sw) {
    const auto it = model.switches.find(sw);
    return it == model.switches.end() ? 0 : it->second.cancelState;
  };
  for (const auto& [div, id] : stops) {
    Element e;
    e.kind = ElementKind::Stop;
    e.id = id;
    e.divisionId = div;
    const Stop& stop = model.stops.at(id);
    e.name = stop.name;
    if (stop.controllingSwitchId != 0) {
      e.cancelState = cancelStateOf(player(stop.controllingSwitchId));
      if (e.cancelState == 0) e.cancelState = cancelStateOf(stop.controllingSwitchId);
    }
    out.push_back(std::move(e));
  }

  // Couplers: whatever switch a key action waits on. A coupler belongs to the
  // manual it is played from -- Swell to Great is part of the Great's
  // registration -- so the vote is the source keyboard's division.
  //
  // A coupler can be worked through a delay (Friesach): the knob conditions a
  // ramp, and the ramp's top stage engages the switch the key action waits
  // on. No switch linkage leads from there back to the knob, so the coupler
  // had no knob to capture and general combinations left it out (#90). Its
  // owner is the switch that conditions the ramp.
  std::unordered_map<Id, Id> delayedBy;
  {
    std::unordered_map<Id, Id> conditionOfControl;
    for (const auto& l : model.controlLinkages)
      if (l.conditionSwitchId != 0) conditionOfControl.emplace(l.destControlId, l.conditionSwitchId);
    for (const auto& st : model.controlStageSwitches) {
      const auto it = conditionOfControl.find(st.controlId);
      if (it != conditionOfControl.end()) delayedBy.emplace(st.controlledSwitchId, it->second);
    }
  }
  // The drawn knobs wired straight into each switch. Ashton wires two into
  // every coupler's node, "Coup.. swell to great" and "Coup.. Swell to great
  // norm", and the knob standing for the node is the first one found: the
  // one players draw was left out of every capture and cancel (#258). Each
  // of them is the coupler.
  //
  // A knob holds its switch: it latches, and its wire engages and disengages
  // with it (1/2). A reversible piston springs back and flips the switch at
  // each press (3/7), and a helper ("__mirror of 8018", the second drawing of
  // a knob, wired both ways) is the knob itself again. Taken as couplers, the
  // player's crescendo "drew" Alessandria's II-I piston and so flipped II 8 I
  // off, then took the mirror back and the coupler with it (#1356).
  std::unordered_map<Id, std::vector<Id>> knobsInto;
  for (const auto& l : readableSwitchLinkages(model.switchLinkages)) {
    if (l.sourceSwitchId == l.destSwitchId || !l.sourceWhenEngaged) continue;
    if (l.engageAction != 1 || l.disengageAction != 2) continue;
    const auto it = model.switches.find(l.sourceSwitchId);
    if (it == model.switches.end() || !it->second.latching || it->second.name.rfind("__", 0) == 0) continue;
    if (it->second.dispInstanceId != 0 && it->second.clickable) knobsInto[l.destSwitchId].push_back(l.sourceSwitchId);
  }

  std::map<Id, Vote> couplers;
  std::unordered_set<Id> bassOrMelody;
  // Switches whose keys play while they are off: unison offs.
  std::unordered_set<Id> unisonOffs;
  // One switch the keys wait on, played from division `div`. `off`: the keys
  // play while it is off.
  auto addCondition = [&](Id conditionSwitchId, Id div, bool extreme, bool off = false) {
    Id condition = conditionSwitchId;
    if (const auto d = delayedBy.find(condition); d != delayedBy.end()) condition = d->second;
    const Id sw = player(condition);
    if (notRegistration.count(sw) != 0 || notRegistration.count(conditionSwitchId) != 0) return;
    couplers[sw].add(playedDivision(model, div));
    if (extreme) bassOrMelody.insert(sw);
    if (off) unisonOffs.insert(sw);
    if (const auto k = knobsInto.find(condition); k != knobsInto.end())
      for (Id knob : k->second)
        if (knob != sw && notRegistration.count(knob) == 0) {
          couplers[knob].add(playedDivision(model, div));
          if (extreme) bassOrMelody.insert(knob);
          if (off) unisonOffs.insert(knob);
        }
  };
  auto addActions = [&](const std::vector<KeyAction>& actions, Id fallbackDivision) {
    for (const KeyAction& ka : actions) {
      if (ka.conditionSwitchId == 0) continue;
      Id div = ka.sourceDivision != 0 ? ka.sourceDivision
                                      : divisionOfKeyboard(model, ka.sourceKeyboard);
      if (div == 0) div = fallbackDivision;
      addCondition(ka.conditionSwitchId, div, ka.actionType == 2 || ka.actionType == 3, !ka.conditionWhenEngaged);
    }
  };
  addActions(model.keyActions, 0);
  for (const auto& [id, div] : model.divisions) addActions(div.keyActions, id);

  // A unison off is written into each key's own wire: the key's switch
  // drives its note's division input, gated on the knob. Ashton's "3. unison
  // off" waits on no key action at all, and no unison off of its was ever
  // stored or cancelled (#591). The knob belongs to the division it silences.
  // It gates the whole division: a knob that gates a few keys is a compass
  // switch, which adds the top notes (Bückeburg's "Compass Selection"), and
  // belongs to the console.
  if (!model.divisionInputs.empty()) {
    std::unordered_map<Id, Id> inputDivision;
    std::map<Id, int> inputsOf;  // division -> its key inputs
    for (const auto& in : model.divisionInputs) {
      inputDivision.emplace(in.switchId, in.divisionId);
      ++inputsOf[in.divisionId];
    }
    std::map<std::pair<Id, Id>, int> gated;  // (knob, division) -> inputs gated
    std::set<Id> gatedOff;                   // knobs whose inputs play while they are off
    for (const auto& l : model.switchLinkages) {
      if (l.conditionSwitchId == 0) continue;
      const auto d = inputDivision.find(l.destSwitchId);
      if (d == inputDivision.end()) continue;
      ++gated[{l.conditionSwitchId, d->second}];
      if (!l.conditionWhenEngaged) gatedOff.insert(l.conditionSwitchId);
    }
    for (const auto& [key, n] : gated)
      if (2 * n >= inputsOf[key.second]) addCondition(key.first, key.second, false, gatedOff.count(key.first) != 0);
  }

  // Tremulants: the division of the stops whose pipes they shake.
  std::map<Id, Vote> tremulants;
  {
    std::unordered_map<Id, Vote> byTrem;
    if (!model.tremulantPipes.empty())
      for (const auto& [sid, stop] : model.stops)
        for (const auto& entry : stop.ranks) {
          const auto rit = model.ranks.find(entry.rankId);
          if (rit == model.ranks.end()) continue;
          for (const Pipe& p : rit->second.pipes) {
            const auto tp = model.tremulantPipes.find(p.pipeId);
            if (tp != model.tremulantPipes.end()) byTrem[tp->second.tremulantId].add(playedDivision(model, stop.divisionId));
          }
        }
    for (const auto& [id, t] : model.tremulants) {
      if (t.controllingSwitchId == 0) continue;
      const Id sw = player(t.controllingSwitchId);
      if (notRegistration.count(sw) != 0) continue;
      const auto v = byTrem.find(id);
      if (v != byTrem.end()) tremulants[sw].add(v->second.result());
      else tremulants[sw].add(0);
    }
    // A file with no tremulant rows but switches flagged as tremulants.
    for (const auto& [sid, sw] : model.switches)
      if (sw.isTremulant && notRegistration.count(sid) == 0 && tremulants.count(sid) == 0)
        tremulants[sid].add(0);
    // A sampled tremulant has no tremulant row: its knob switches the
    // tremulant's own recordings in, and Hauptwerk knows it by its
    // assignment code, 1710 for the first manual's, 1720 for the second's.
    // Alessandria, Giubiasco and Melcer play their tremulants this way, and
    // no general stored them and no cancel put them in (#1235). The knob
    // belongs to its manual's division.
    for (const auto& [sid, sw] : model.switches) {
      if (sw.asgnCode < 1700 || sw.asgnCode >= 1800 || tremulants.count(sid) != 0) continue;
      const Id knob = player(sid);
      if (tremulants.count(knob) != 0) continue;
      Id div = 0;
      const int manual = (sw.asgnCode - 1700) / 10;
      for (const auto& [did, d] : model.divisions)
        if (manual > 0 && d.manualNumber == manual) div = did;
      tremulants[knob].add(playedDivision(model, div));
    }
  }

  std::unordered_set<Id> taken;
  auto addSwitch = [&](Id sw, Id div) {
    if (!playerCanMove(sw) && !playerCanMove(player(sw))) return;
    if (!taken.insert(sw).second) return;
    Element e;
    e.kind = ElementKind::Switch;
    e.id = sw;
    e.divisionId = div;
    const auto it = model.switches.find(sw);
    e.name = it != model.switches.end() ? it->second.name : std::string();
    e.bassOrMelody = bassOrMelody.count(sw) != 0 || (it != model.switches.end() && it->second.bassOrMelody);
    e.unisonOff = unisonOffs.count(sw) != 0;
    e.cancelState = cancelStateOf(sw);
    out.push_back(std::move(e));
  };
  for (const auto& [sw, vote] : couplers) addSwitch(sw, vote.result());
  for (const auto& [sid, sw] : model.switches)
    if (sw.isCoupler && notRegistration.count(sid) == 0) addSwitch(sid, 0);
  for (const auto& [sw, vote] : tremulants) addSwitch(sw, vote.result());
  // A knob that chooses the ranks of a stop (#1805), such as the "16" beside a
  // Clarinet drawn at 8' or 16', is part of what the stop sounds: a general,
  // a cancel and a mark in the score hold it. It plays some stops while it is
  // off and others while it is on, and only a few. The organ's own generals
  // tell any other: what they store is registration.
  for (const auto& s : selectors(model, playerSwitch)) {
    if (!(s.both && s.stops <= kMaxSelectedStops) && !s.stored) continue;
    if (notRegistration.count(s.switchId) != 0) continue;
    const size_t before = out.size();
    addSwitch(s.switchId, playedDivision(model, model.stops.at(s.stopId).divisionId));
    if (out.size() > before) out.back().selects = true;
  }
  // A knob the organ's own combinations store, whose wiring reaches a stop, is
  // registration at any distance (#1847). Caen's "Anches GO" holds the reeds of
  // the Grand Orgue through two switches nobody sees, and no key action waits
  // on it as on its three sisters: no general stored it, and the reeds a
  // general drew stayed silent. A knob the organ starts with drawn, such as a
  // wind valve of Stralsund, is left to the console: a general cancel, or a
  // general saved before the knob was known, would shut the wind.
  {
    std::set<Id> stored;
    for (const auto& [id, combo] : model.combinations) {
      if (combo.isCancel()) continue;
      for (const auto& e : combo.elements)
        stored.insert(player(e.capturedSwitchId != 0 ? e.capturedSwitchId : e.controlledSwitchId));
    }
    std::unordered_map<Id, std::vector<Id>> leadsTo;
    for (const auto& l : model.switchLinkages) {
      leadsTo[l.sourceSwitchId].push_back(l.destSwitchId);
      if (l.conditionSwitchId != 0) leadsTo[l.conditionSwitchId].push_back(l.destSwitchId);
    }
    std::unordered_map<Id, std::vector<Id>> stopsOn;  // switch -> divisions of the stops it works
    for (const auto& [id, stop] : model.stops)
      if (stop.controllingSwitchId != 0 && !isEffect(model, stop) && !onBlower(stop))
        stopsOn[stop.controllingSwitchId].push_back(stop.divisionId);
    constexpr int kSteps = 6;
    for (const Id sw : stored) {
      const auto it = model.switches.find(sw);
      if (it == model.switches.end() || taken.count(sw) != 0 || notRegistration.count(sw) != 0) continue;
      const Switch& knob = it->second;
      if (!knob.latching || knob.defaultEngaged || knob.dispInstanceId == 0 || !(knob.clickable || knob.accessibleForInput)) continue;
      if (mentions(knob.name, "blower") || mentions(knob.name, "motor") || mentions(knob.name, "noise")) continue;
      Vote vote;
      std::unordered_set<Id> seen{sw};
      std::vector<Id> now{sw}, next;
      for (int step = 0; step < kSteps && !now.empty(); ++step) {
        next.clear();
        for (const Id from : now)
          if (const auto to = leadsTo.find(from); to != leadsTo.end())
            for (const Id dest : to->second) {
              if (!seen.insert(dest).second) continue;
              next.push_back(dest);
              if (const auto on = stopsOn.find(dest); on != stopsOn.end())
                for (const Id division : on->second) vote.add(playedDivision(model, division));
            }
        now.swap(next);
      }
      if (vote.any) addSwitch(sw, vote.result());
    }
  }

  // A keyboard can play more than one division: Caen's Grand Orgue keys
  // play "GrandOrgue" (the fonds) and "GrandOrgueAnches" (the reeds), the
  // second named by the keyboard's second division hint. They are one
  // manual to the player, so its divisionals take both (#1523): a division
  // played from one keyboard only belongs to that keyboard's own division.
  {
    std::unordered_map<Id, Id> partOf;
    for (const auto& [id, div] : model.divisions) {
      if (div.keyboardIds.size() != 1) continue;
      const Id own = divisionOfKeyboard(model, div.keyboardIds.front());
      if (own != 0 && own != id && model.divisions.count(own) != 0) partOf.emplace(id, own);
    }
    for (auto& e : out)
      if (const auto it = partOf.find(e.divisionId); it != partOf.end()) e.divisionId = it->second;
  }
  if (onConsole)
    out.erase(std::remove_if(out.begin(), out.end(),
                             [&](const Element& e) { return !onConsole(e); }),
              out.end());
  return out;
}

namespace {

// The rows of one manual, lowest division number first.
std::vector<Id> rowsOfManual(const OrganModel& model, const std::vector<PlayerCombinations::Division>& rows,
                             int manual) {
  std::vector<Id> ids;
  for (const auto& r : rows)
    if (divisionKeyboard(model, r.divisionId) == manual) ids.push_back(r.divisionId);
  std::sort(ids.begin(), ids.end());
  return ids;
}

}  // namespace

int PlayerCombinations::manualSlot(const OrganModel& model, const std::vector<Division>& rows, Id division) {
  const int manual = divisionKeyboard(model, division);
  if (manual < 0) return -1;
  const auto ids = rowsOfManual(model, rows, manual);
  const auto it = std::find(ids.begin(), ids.end(), division);
  return it == ids.end() ? -1 : manual + 1000 * static_cast<int>(it - ids.begin());
}

Id PlayerCombinations::divisionAtSlot(const OrganModel& model, const std::vector<Division>& rows, int slot) {
  if (slot < 0) return 0;
  const auto ids = rowsOfManual(model, rows, slot % 1000);
  const size_t ordinal = static_cast<size_t>(slot / 1000);
  return ordinal < ids.size() ? ids[ordinal] : 0;
}

std::vector<PlayerCombinations::Division> PlayerCombinations::divisionsOf(
    const OrganModel& model, const std::vector<Element>& elements) {
  std::set<Id> used;
  for (const auto& e : elements)
    if (e.divisionId != 0) used.insert(e.divisionId);
  std::vector<std::pair<std::pair<int, Id>, Division>> ordered;
  for (Id id : used) {
    Division d;
    d.divisionId = id;
    int manual = 1000;
    const auto it = model.divisions.find(id);
    if (it != model.divisions.end()) {
      d.name = it->second.name;
      manual = it->second.manualNumber;
    }
    if (d.name.empty()) d.name = "Division " + std::to_string(id);
    ordered.push_back({{manual, id}, std::move(d)});
  }
  std::sort(ordered.begin(), ordered.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<Division> out;
  for (auto& [k, d] : ordered) out.push_back(std::move(d));
  return out;
}

void PlayerCombinations::reset(std::vector<Element> elements,
                               std::vector<Division> divisions) {
  elements_ = std::move(elements);
  divisions_ = std::move(divisions);
  const Registration blank{false, std::vector<char>(elements_.size(), 0)};
  generals_.assign(kMaxGenerals + 1, blank);
  generalNames_.assign(kMaxGenerals + 1, std::string());
  frames_.assign(kMaxFrames + 1, blank);
  crescendo_.assign(kCrescendoSteps + 1, blank);
  crescendoDrew_.assign(elements_.size(), 0);
  reversibles_.assign(kMaxReversibles + 1, blank);
  reversibleDrew_.assign(kMaxReversibles + 1, std::vector<char>(elements_.size(), 0));
  scopes_.assign(kMaxScoped + 1, blank);
  scoped_.assign(kMaxScoped + 1, blank);
  scopedLit_.assign(kMaxScoped + 1, 0);
  scopedRowNames_.assign(kMaxScoped / kScopedPerRow, std::string());
  reversibleNames_.assign(kMaxReversibles + 1, std::string());
  scopedNames_.assign(kMaxScoped + 1, std::string());
  divisionals_.assign(divisions_.size() * (kMaxDivisionals + 1), blank);
  levelDivisionals_.assign(divisions_.size() * (kMaxLevels - 1) * (kMaxDivisionals + 1), blank);
  litDivisional_.assign(divisions_.size(), 0);
  litLevel_.assign(divisions_.size(), 1);
  clearAll();
}

PlayerCombinations PlayerCombinations::emptyTwin() const {
  PlayerCombinations twin;
  twin.reset(elements_, divisions_);
  twin.ownLevels_ = ownLevels_;
  twin.levelSource_ = levelSource_;
  twin.emptyCancels_ = emptyCancels_;
  twin.leaveBassAndMelody_ = leaveBassAndMelody_;
  twin.keepLit_ = keepLit_;
  // A flash under way keeps what was lit before it: no longer true here.
  twin.litMoves_ = litMoves_ + 1;
  return twin;
}

void PlayerCombinations::clearAll() {
  generalCount_ = kDefaultGenerals;
  divisionalCount_ = kDefaultDivisionals;
  std::fill(crescendoDrew_.begin(), crescendoDrew_.end(), 0);
  crescendoStep_ = 0;
  for (auto* bank : {&generals_, &frames_, &divisionals_, &levelDivisionals_, &crescendo_,
                     &reversibles_, &scopes_, &scoped_})
    for (auto& r : *bank) {
      r.set = false;
      std::fill(r.drawn.begin(), r.drawn.end(), 0);
    }
  for (auto& drew : reversibleDrew_) std::fill(drew.begin(), drew.end(), 0);
  reversibleCount_ = 0;
  scopedCount_ = 0;
  for (auto& name : scopedRowNames_) name.clear();
  for (auto& name : reversibleNames_) name.clear();
  for (auto& name : scopedNames_) name.clear();
  for (auto& name : generalNames_) name.clear();
  divisionalNames_.clear();
  frame_ = 0;
  levelOnly_ = false;
  lastDivisional_ = 0;
  ownLevel_ = 1;
  unlight();
}

int PlayerCombinations::memoryLevel() const { return ownLevels_ ? ownLevel_ : 1; }

bool PlayerCombinations::stepOwnDivisionalLevel(int by) {
  const int to = std::clamp(ownLevel_ + by, 1, kMaxLevels);
  if (to == ownLevel_) return false;
  ownLevel_ = to;
  return true;
}

int PlayerCombinations::generalLevel() const {
  const int size = levelSource_ ? levelSource_() : 0;
  if (size < 1 || frame_ < 1) return 1;
  return std::min((frame_ - 1) / size + 1, kMaxLevels);
}

namespace {
// One line in the file: no line ends or tabs, and no space at either end.
std::string oneLine(std::string name) {
  for (auto& c : name)
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  const auto first = name.find_first_not_of(' ');
  const auto last = name.find_last_not_of(' ');
  return first == std::string::npos ? std::string() : name.substr(first, last - first + 1);
}

const std::string& nameAt(const std::vector<std::string>& names, int n) {
  static const std::string none;
  return n >= 1 && static_cast<size_t>(n) < names.size() ? names[static_cast<size_t>(n)] : none;
}
} // namespace

const std::string& PlayerCombinations::reversibleName(int n) const { return nameAt(reversibleNames_, n); }

void PlayerCombinations::setReversibleName(int n, std::string name) {
  if (n < 1 || static_cast<size_t>(n) >= reversibleNames_.size()) return;
  reversibleNames_[static_cast<size_t>(n)] = oneLine(std::move(name));
}

const std::string& PlayerCombinations::scopedName(int n) const { return nameAt(scopedNames_, n); }

void PlayerCombinations::setScopedName(int n, std::string name) {
  if (n < 1 || static_cast<size_t>(n) >= scopedNames_.size()) return;
  scopedNames_[static_cast<size_t>(n)] = oneLine(std::move(name));
}

const std::string& PlayerCombinations::generalName(int n) const {
  static const std::string none;
  return n >= 1 && n <= kMaxGenerals && static_cast<size_t>(n) < generalNames_.size()
             ? generalNames_[static_cast<size_t>(n)]
             : none;
}

void PlayerCombinations::setGeneralName(int n, std::string name) {
  if (n < 1 || n > kMaxGenerals || static_cast<size_t>(n) >= generalNames_.size()) return;
  // One line in the file: no line ends, and no space at either end.
  for (auto& c : name)
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  const auto first = name.find_first_not_of(' ');
  const auto last = name.find_last_not_of(' ');
  generalNames_[static_cast<size_t>(n)] = first == std::string::npos ? std::string() : name.substr(first, last - first + 1);
}

const std::string& PlayerCombinations::divisionalName(Id divisionId, int n) const {
  static const std::string none;
  const auto it = divisionalNames_.find({divisionId, nameKey(memoryLevel(), n)});
  return it != divisionalNames_.end() ? it->second : none;
}

void PlayerCombinations::setDivisionalName(Id divisionId, int n, std::string name) {
  setDivisionalNameAt(divisionId, memoryLevel(), n, std::move(name));
}

bool PlayerCombinations::anyDivisionalNamed() const {
  const int level = memoryLevel();
  for (const auto& named : divisionalNames_) {
    const int key = named.first.second - 1;
    if (key / (kMaxDivisionals + 1) + 1 == level && key % (kMaxDivisionals + 1) + 1 <= divisionalCount_)
      return true;
  }
  return false;
}

void PlayerCombinations::setDivisionalNameAt(Id divisionId, int level, int n, std::string name) {
  if (n < 1 || n > kMaxDivisionals || level < 1 || level > kMaxLevels ||
      divisionIndex(divisionId) < 0)
    return;
  for (auto& c : name)
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  const auto first = name.find_first_not_of(' ');
  const auto last = name.find_last_not_of(' ');
  const std::pair<Id, int> key{divisionId, nameKey(level, n)};
  if (first == std::string::npos) divisionalNames_.erase(key);
  else divisionalNames_[key] = name.substr(first, last - first + 1);
}

void PlayerCombinations::setGeneralCount(int n) {
  generalCount_ = std::clamp(n, 1, kMaxGenerals);
}

int PlayerCombinations::steppedGeneralCount(int count, int direction) {
  int n = count;
  if (direction > 0)
    n = count < 10 ? count + 1 : (count / 10 + 1) * 10;
  else if (direction < 0)
    n = count <= 10 ? count - 1 : (count % 10 != 0 ? count / 10 * 10 : count - 10);
  return std::clamp(n, 1, kMaxGenerals);
}

void PlayerCombinations::setDivisionalCount(int n) {
  divisionalCount_ = std::clamp(n, 1, kMaxDivisionals);
}

int PlayerCombinations::divisionIndex(Id divisionId) const {
  for (size_t i = 0; i < divisions_.size(); ++i)
    if (divisions_[i].divisionId == divisionId) return static_cast<int>(i);
  return -1;
}

PlayerCombinations::Registration* PlayerCombinations::slotOf(int d, int level, int n) {
  if (d < 0 || n < 1 || n > kMaxDivisionals || level < 1 || level > kMaxLevels) return nullptr;
  if (level == 1)
    return &divisionals_[static_cast<size_t>(d) * (kMaxDivisionals + 1) + static_cast<size_t>(n)];
  return &levelDivisionals_[(static_cast<size_t>(d) * (kMaxLevels - 1) + static_cast<size_t>(level - 2)) *
                                (kMaxDivisionals + 1) +
                            static_cast<size_t>(n)];
}

PlayerCombinations::Registration* PlayerCombinations::divisionalAt(Id divisionId, int level, int n) {
  if (n > divisionalCount_) return nullptr;
  return slotOf(divisionIndex(divisionId), level, n);
}

PlayerCombinations::Registration* PlayerCombinations::divisional(Id divisionId, int n) {
  return divisionalAt(divisionId, memoryLevel(), n);
}

const PlayerCombinations::Registration* PlayerCombinations::divisional(Id divisionId,
                                                                       int n) const {
  return const_cast<PlayerCombinations*>(this)->divisional(divisionId, n);
}

void PlayerCombinations::setKeptOn(const std::function<bool(const Element&)>& kept) {
  for (size_t i = 0; i < elements_.size(); ++i) {
    elements_[i].keptOn = kept && kept(elements_[i]);
    if (!elements_[i].keptOn) continue;
    // The player's own from here on: no step and no reversible takes it back.
    crescendoDrew_[i] = 0;
    for (auto& drew : reversibleDrew_)
      if (i < drew.size()) drew[i] = 0;
  }
}

void PlayerCombinations::captureInto(Registration& r, Id divisionScope, bool all,
                                     const Reader& isEngaged) const {
  r.set = true;
  for (size_t i = 0; i < elements_.size(); ++i) {
    const Element& e = elements_[i];
    const bool inScope = all || e.divisionId == divisionScope;
    r.drawn[i] = inScope && !unstored(e) && isEngaged && isEngaged(e) ? 1 : 0;
  }
}

void PlayerCombinations::recallInto(const Registration& r, Id divisionScope,
                                    bool all, std::vector<Change>& out) const {
  if (!r.set) return;
  for (size_t i = 0; i < elements_.size(); ++i) {
    const Element& e = elements_[i];
    if (!all && e.divisionId != divisionScope) continue;
    if (left(e)) continue;
    out.push_back({e.kind, e.id, r.drawn[i] != 0});
  }
}

bool PlayerCombinations::captureGeneral(int n, const Reader& isEngaged) {
  if (n < 1 || n > generalCount_) return false;
  captureInto(generals_[static_cast<size_t>(n)], 0, true, isEngaged);
  lightGeneral(n);
  return true;
}

bool PlayerCombinations::storeGeneral(int n, const Reader& isEngaged) {
  if (n < 1 || n > kMaxGenerals) return false;
  if (n > generalCount_) setGeneralCount(n);
  captureInto(generals_[static_cast<size_t>(n)], 0, true, isEngaged);
  return true;
}

bool PlayerCombinations::storeDivisional(Id divisionId, int n, const Reader& isEngaged) {
  if (n < 1 || n > kMaxDivisionals) return false;
  if (n > divisionalCount_) setDivisionalCount(n);
  Registration* r = divisionalAt(divisionId, 1, n);
  if (r == nullptr) return false;
  captureInto(*r, divisionId, false, isEngaged);
  return true;
}

bool PlayerCombinations::storeFrame(int oneBased, const Reader& isEngaged) {
  if (oneBased < 1 || oneBased > kMaxFrames) return false;
  captureInto(frames_[static_cast<size_t>(oneBased)], 0, true, isEngaged);
  return true;
}

bool PlayerCombinations::captureDivisional(Id divisionId, int n,
                                           const Reader& isEngaged) {
  Registration* r = divisional(divisionId, n);
  if (r == nullptr) return false;
  captureInto(*r, divisionId, false, isEngaged);
  lightDivisional(divisionId, n);
  return true;
}

void PlayerCombinations::recallGeneral(int n, std::vector<Change>& out) const {
  if (n < 1 || n > generalCount_) return;
  const Registration& r = generals_[static_cast<size_t>(n)];
  if (!r.set && emptyCancels()) generalCancel(out);
  else recallInto(r, 0, true, out);
}

void PlayerCombinations::recallDivisional(Id divisionId, int n,
                                          std::vector<Change>& out) const {
  const Registration* r = divisional(divisionId, n);
  if (r == nullptr) return;
  if (!r->set && emptyCancels()) divisionalCancel(divisionId, out);
  else recallInto(*r, divisionId, false, out);
}

// A cancel puts every element off, draws those whose switch says so and
// leaves alone those whose switch says leave it: a GrandOrgue set's GCState.
// It leaves what the player keeps on as well.
void PlayerCombinations::generalCancel(std::vector<Change>& out) const {
  for (const auto& e : elements_)
    if (e.cancelState >= 0 && !e.keptOn) out.push_back({e.kind, e.id, e.cancelState == 1});
}

void PlayerCombinations::divisionalCancel(Id divisionId,
                                          std::vector<Change>& out) const {
  for (const auto& e : elements_)
    if (e.divisionId == divisionId && e.cancelState >= 0 && !e.keptOn)
      out.push_back({e.kind, e.id, e.cancelState == 1});
}

bool PlayerCombinations::captureReversible(int n, const Reader& isEngaged) {
  if (n < 1 || n > kMaxReversibles) return false;
  captureInto(reversibles_[static_cast<size_t>(n)], 0, true, isEngaged);
  // A new scope: nothing of it is the piston's yet.
  auto& drew = reversibleDrew_[static_cast<size_t>(n)];
  std::fill(drew.begin(), drew.end(), 0);
  return true;
}

void PlayerCombinations::fireReversible(int n, const Reader& isEngaged, std::vector<Change>& out) {
  if (n < 1 || n > kMaxReversibles || !isEngaged) return;
  const Registration& r = reversibles_[static_cast<size_t>(n)];
  if (!r.set) return;
  auto& drew = reversibleDrew_[static_cast<size_t>(n)];
  size_t scope = 0;
  bool allOn = true;
  for (size_t i = 0; i < elements_.size(); ++i) {
    if (!r.drawn[i] || elements_[i].keptOn) continue;
    ++scope;
    if (!isEngaged(elements_[i])) allOn = false;
  }
  if (scope == 0) return;
  for (size_t i = 0; i < elements_.size(); ++i) {
    const Element& e = elements_[i];
    if (!r.drawn[i] || e.keptOn) continue;
    if (!allOn) {
      // Draw what is off, and remember it as the piston's.
      if (!isEngaged(e)) {
        out.push_back({e.kind, e.id, true});
        drew[i] = 1;
      }
    } else if (scope == 1 || drew[i]) {
      // All on: back go the piston's own, or the one element of a toggle.
      out.push_back({e.kind, e.id, false});
      drew[i] = 0;
    }
  }
}

bool PlayerCombinations::reversibleLit(int n, const Reader& isEngaged) const {
  if (!reversibleSet(n) || !isEngaged) return false;
  const Registration& r = reversibles_[static_cast<size_t>(n)];
  bool any = false;
  for (size_t i = 0; i < elements_.size(); ++i) {
    if (!r.drawn[i] || elements_[i].keptOn) continue;
    if (!isEngaged(elements_[i])) return false;
    any = true;
  }
  return any;
}

void PlayerCombinations::setReversibleCount(int n) { reversibleCount_ = std::clamp(n, 0, kMaxReversibles); }

bool PlayerCombinations::reversibleSet(int n) const {
  return n >= 1 && n <= kMaxReversibles && static_cast<size_t>(n) < reversibles_.size() &&
         reversibles_[static_cast<size_t>(n)].set;
}

void PlayerCombinations::clearReversible(int n) {
  if (n < 1 || n > kMaxReversibles) return;
  Registration& r = reversibles_[static_cast<size_t>(n)];
  r.set = false;
  std::fill(r.drawn.begin(), r.drawn.end(), 0);
  auto& drew = reversibleDrew_[static_cast<size_t>(n)];
  std::fill(drew.begin(), drew.end(), 0);
  if (static_cast<size_t>(n) < reversibleNames_.size()) reversibleNames_[static_cast<size_t>(n)].clear();
}

// ---------------------------------------------------------- scoped pistons

void PlayerCombinations::setScopedCount(int n) { scopedCount_ = std::clamp(n, 0, kMaxScoped); }

bool PlayerCombinations::setScope(int n, const Reader& isEngaged) {
  if (n < 1 || n > kMaxScoped || !isEngaged) return false;
  Registration& scope = scopes_[static_cast<size_t>(n)];
  scope.set = true;
  for (size_t i = 0; i < elements_.size(); ++i) scope.drawn[i] = isEngaged(elements_[i]) ? 1 : 0;
  // What it held outside the new scope can no longer be recalled.
  Registration& r = scoped_[static_cast<size_t>(n)];
  for (size_t i = 0; i < elements_.size(); ++i)
    if (!scope.drawn[i]) r.drawn[i] = 0;
  return true;
}

bool PlayerCombinations::scopeSet(int n) const {
  return n >= 1 && n <= kMaxScoped && static_cast<size_t>(n) < scopes_.size() && scopes_[static_cast<size_t>(n)].set;
}

bool PlayerCombinations::inScope(int n, size_t element) const {
  return scopeSet(n) && element < elements_.size() && scopes_[static_cast<size_t>(n)].drawn[element] != 0;
}

bool PlayerCombinations::captureScoped(int n, const Reader& isEngaged) {
  if (!scopeSet(n) || !isEngaged) return false;
  Registration& r = scoped_[static_cast<size_t>(n)];
  r.set = true;
  for (size_t i = 0; i < elements_.size(); ++i)
    r.drawn[i] = inScope(n, i) && !unstored(elements_[i]) && isEngaged(elements_[i]) ? 1 : 0;
  lightScoped(n);
  return true;
}

bool PlayerCombinations::scopedSet(int n) const {
  return scopeSet(n) && scoped_[static_cast<size_t>(n)].set;
}

void PlayerCombinations::recallScoped(int n, std::vector<Change>& out) const {
  if (!scopeSet(n)) return;
  const Registration& r = scoped_[static_cast<size_t>(n)];
  // Never stored: nothing, unless empty pistons cancel what they could set.
  if (!r.set && !emptyCancels()) return;
  for (size_t i = 0; i < elements_.size(); ++i) {
    if (!inScope(n, i) || left(elements_[i])) continue;
    out.push_back({elements_[i].kind, elements_[i].id, r.set && r.drawn[i] != 0});
  }
}

void PlayerCombinations::drawScope(int n, std::vector<Change>& out) const {
  if (!scopeSet(n)) return;
  for (size_t i = 0; i < elements_.size(); ++i)
    if (!elements_[i].keptOn) out.push_back({elements_[i].kind, elements_[i].id, inScope(n, i)});
}

void PlayerCombinations::clearScoped(int n) {
  if (n < 1 || n > kMaxScoped) return;
  for (auto* bank : {&scopes_, &scoped_}) {
    Registration& r = (*bank)[static_cast<size_t>(n)];
    r.set = false;
    std::fill(r.drawn.begin(), r.drawn.end(), 0);
  }
  scopedLit_[static_cast<size_t>(n)] = 0;
  if (static_cast<size_t>(n) < scopedNames_.size()) scopedNames_[static_cast<size_t>(n)].clear();
}

void PlayerCombinations::lightScoped(int n) {
  if (n < 1 || n > kMaxScoped) return;
  ++litMoves_;
  litGeneral_ = 0;
  // One scoped piston lit at a time: the last one pressed (#1730).
  std::fill(scopedLit_.begin(), scopedLit_.end(), 0);
  scopedLit_[static_cast<size_t>(n)] = 1;
}

bool PlayerCombinations::scopedLit(int n) const {
  return n >= 1 && n <= kMaxScoped && static_cast<size_t>(n) < scopedLit_.size() &&
         scopedLit_[static_cast<size_t>(n)] != 0;
}

const std::string& PlayerCombinations::scopedRowName(int row) const {
  static const std::string none;
  if (row < 0 || static_cast<size_t>(row) >= scopedRowNames_.size()) return none;
  return scopedRowNames_[static_cast<size_t>(row)];
}

void PlayerCombinations::setScopedRowName(int row, std::string name) {
  if (row < 0 || static_cast<size_t>(row) >= scopedRowNames_.size()) return;
  // One line in the file: no line breaks, no spaces at the ends.
  for (char& c : name)
    if (c == '\n' || c == '\r') c = ' ';
  const auto first = name.find_first_not_of(' ');
  const auto last = name.find_last_not_of(' ');
  scopedRowNames_[static_cast<size_t>(row)] = first == std::string::npos ? std::string() : name.substr(first, last - first + 1);
}

bool PlayerCombinations::generalSet(int n) const {
  return n >= 1 && n <= kMaxGenerals && generals_[static_cast<size_t>(n)].set;
}

bool PlayerCombinations::divisionalSet(Id divisionId, int n) const {
  const Registration* r = divisional(divisionId, n);
  return r != nullptr && r->set;
}

int PlayerCombinations::litDivisional(Id divisionId) const {
  const int d = divisionIndex(divisionId);
  if (d < 0 || litLevel_[static_cast<size_t>(d)] != memoryLevel()) return 0;
  return litDivisional_[static_cast<size_t>(d)];
}

int PlayerCombinations::lastDivisional() const {
  if (lastDivisional_ < 1) return 0;
  for (const auto& division : divisions_)
    if (litDivisional(division.divisionId) == lastDivisional_) return lastDivisional_;
  return 0;
}

void PlayerCombinations::registrationMoved(Id divisionId) {
  if (!keepLit_) unlightDivisions(divisionId);
}

void PlayerCombinations::saveLit(LitState& to) const {
  to.general = litGeneral_;
  to.divisional = litDivisional_;  // same sizes each time: no allocation after the first
  to.level = litLevel_;
  to.scoped = scopedLit_;
  to.lastDivisional = lastDivisional_;
  to.moves = litMoves_;
}

void PlayerCombinations::restoreLit(const LitState& from) {
  if (from.moves != litMoves_) return;
  litGeneral_ = from.general;
  if (from.divisional.size() == litDivisional_.size()) litDivisional_ = from.divisional;
  if (from.level.size() == litLevel_.size()) litLevel_ = from.level;
  if (from.scoped.size() == scopedLit_.size()) scopedLit_ = from.scoped;
  lastDivisional_ = from.lastDivisional;
}

void PlayerCombinations::unlightDivisions(Id divisionId) {
  ++litMoves_;
  litGeneral_ = 0;
  std::fill(scopedLit_.begin(), scopedLit_.end(), 0);
  if (divisionId == kEveryDivision) {
    std::fill(litDivisional_.begin(), litDivisional_.end(), 0);
    return;
  }
  const int d = divisionIndex(divisionId);
  if (d >= 0) litDivisional_[static_cast<size_t>(d)] = 0;
}

// A general describes the whole console, so it replaces every lit piston; a
// divisional describes one division, so it only unlights the general.
void PlayerCombinations::clearGeneral(int n) {
  if (n < 1 || n > kMaxGenerals) return;
  Registration& r = generals_[static_cast<size_t>(n)];
  r.set = false;
  std::fill(r.drawn.begin(), r.drawn.end(), 0);
  if (static_cast<size_t>(n) < generalNames_.size()) generalNames_[static_cast<size_t>(n)].clear();
  if (litGeneral_ == n) litGeneral_ = 0;
}

void PlayerCombinations::clearDivisional(Id divisionId, int n) {
  const int d = divisionIndex(divisionId);
  const int level = memoryLevel();
  Registration* slot = slotOf(d, level, n);
  if (slot == nullptr) return;
  slot->set = false;
  std::fill(slot->drawn.begin(), slot->drawn.end(), 0);
  divisionalNames_.erase({divisionId, nameKey(level, n)});
  if (static_cast<size_t>(d) < litDivisional_.size() && litDivisional_[static_cast<size_t>(d)] == n &&
      litLevel_[static_cast<size_t>(d)] == level)
    litDivisional_[static_cast<size_t>(d)] = 0;
}

void PlayerCombinations::lightGeneral(int n) {
  unlight();
  litGeneral_ = n;
}

void PlayerCombinations::lightDivisional(Id divisionId, int n) {
  ++litMoves_;
  litGeneral_ = 0;
  lastDivisional_ = n;
  const int d = divisionIndex(divisionId);
  if (d < 0) return;
  litDivisional_[static_cast<size_t>(d)] = n;
  litLevel_[static_cast<size_t>(d)] = memoryLevel();
}

// ------------------------------------------------------------- crescendo

bool PlayerCombinations::crescendoSet(int step) const {
  return step >= 1 && step <= kCrescendoSteps && crescendo_[static_cast<size_t>(step)].set;
}

int PlayerCombinations::crescendoSetCount() const {
  int n = 0;
  for (int s = 1; s <= kCrescendoSteps; ++s) n += crescendoSet(s) ? 1 : 0;
  return n;
}

int PlayerCombinations::crescendoStepOf(int value) {
  if (value <= 0) return 0;
  if (value >= 127) return kCrescendoSteps;
  return std::clamp((value * kCrescendoSteps + 126) / 127, 1, kCrescendoSteps);
}

void PlayerCombinations::moveCrescendo(int step, const Reader& isEngaged,
                                       std::vector<Change>& out) {
  step = std::clamp(step, 0, kCrescendoSteps);
  crescendoStep_ = step;
  // A step never set takes the nearest set one below it.
  const Registration* target = nullptr;
  for (int s = step; s >= 1 && target == nullptr; --s)
    if (crescendo_[static_cast<size_t>(s)].set) target = &crescendo_[static_cast<size_t>(s)];
  for (size_t i = 0; i < elements_.size(); ++i) {
    const Element& e = elements_[i];
    if (left(e)) continue;
    const bool want = target != nullptr && target->drawn[i] != 0;
    const bool on = isEngaged && isEngaged(e);
    if (want) {
      if (!on) {
        out.push_back({e.kind, e.id, true});
        crescendoDrew_[i] = 1;
      }
    } else if (crescendoDrew_[i] != 0) {
      if (on) out.push_back({e.kind, e.id, false});
      crescendoDrew_[i] = 0;
    }
  }
}

bool PlayerCombinations::storeCrescendo(int step, const Reader& isEngaged) {
  if (step < 1 || step > kCrescendoSteps) return false;
  captureInto(crescendo_[static_cast<size_t>(step)], 0, true, isEngaged);
  return true;
}

bool PlayerCombinations::captureCrescendo(int step, const Reader& isEngaged) {
  if (!storeCrescendo(step, isEngaged)) return false;
  const Registration& r = crescendo_[static_cast<size_t>(step)];
  for (size_t i = 0; i < elements_.size(); ++i)
    if (r.drawn[i] != 0 && !elements_[i].keptOn) crescendoDrew_[i] = 1;
  crescendoStep_ = step;
  return true;
}

void PlayerCombinations::clearCrescendo(int step) {
  if (step < 1 || step > kCrescendoSteps) return;
  Registration& r = crescendo_[static_cast<size_t>(step)];
  r.set = false;
  std::fill(r.drawn.begin(), r.drawn.end(), 0);
}

bool PlayerCombinations::fillCrescendo(const std::vector<Suggestion>& graded) {
  if (graded.empty() || crescendoSetCount() > 0) return false;
  // The stops in the order the levels bring them in: PP's, then what P adds,
  // and so on to Tutti. Step s holds the first s/32 of them.
  std::vector<size_t> order;
  std::vector<char> taken(elements_.size(), 0);
  for (const auto& level : graded)
    for (size_t i = 0; i < elements_.size() && i < level.drawn.size(); ++i) {
      const bool kept = i < level.kept.size() && level.kept[i] != 0;
      if (level.drawn[i] != 0 && !kept && taken[i] == 0) {
        taken[i] = 1;
        order.push_back(i);
      }
    }
  if (order.empty()) return false;
  for (int s = 1; s <= kCrescendoSteps; ++s) {
    Registration& r = crescendo_[static_cast<size_t>(s)];
    r.set = true;
    std::fill(r.drawn.begin(), r.drawn.end(), 0);
    const size_t n = std::max<size_t>(1, (order.size() * static_cast<size_t>(s) + kCrescendoSteps - 1) / kCrescendoSteps);
    for (size_t k = 0; k < n && k < order.size(); ++k) r.drawn[order[k]] = 1;
  }
  return true;
}

// --------------------------------------------------------------- stepper

int PlayerCombinations::lastUsedFrame() const {
  for (int n = kMaxFrames; n >= 1; --n)
    if (frames_[static_cast<size_t>(n)].set) return n;
  return 0;
}

bool PlayerCombinations::frameSet(int oneBased) const {
  return oneBased >= 1 && oneBased <= kMaxFrames &&
         frames_[static_cast<size_t>(oneBased)].set;
}

bool PlayerCombinations::fireFrame(int oneBased, bool capturing,
                                   const Reader& isEngaged,
                                   std::vector<Change>& out) {
  frame_ = oneBased;
  levelOnly_ = false;
  Registration& r = frames_[static_cast<size_t>(oneBased)];
  if (capturing) captureInto(r, 0, true, isEngaged);
  else if (!r.set && emptyCancels()) generalCancel(out);
  else recallInto(r, 0, true, out);
  unlight();
  return true;
}

bool PlayerCombinations::stepNext(bool capturing, const Reader& isEngaged,
                                  std::vector<Change>& out) {
  if (levelOnly_) return fireFrame(frame_, capturing, isEngaged, out);  // the level's first general
  if (frame_ >= kMaxFrames) return false;  // held at the end, never wrapped
  return fireFrame(frame_ + 1, capturing, isEngaged, out);
}

bool PlayerCombinations::stepPrev(bool capturing, const Reader& isEngaged,
                                  std::vector<Change>& out) {
  if (frame_ <= 1) return false;
  return fireFrame(frame_ - 1, capturing, isEngaged, out);
}

bool PlayerCombinations::chooseLevel(int firstFrame) {
  if (firstFrame < 1 || firstFrame > kMaxFrames) return false;
  frame_ = firstFrame;
  levelOnly_ = true;
  return true;
}

bool PlayerCombinations::gotoFrame(int oneBased, bool capturing,
                                   const Reader& isEngaged,
                                   std::vector<Change>& out) {
  if (oneBased < 1 || oneBased > kMaxFrames) return false;
  return fireFrame(oneBased, capturing, isEngaged, out);
}

bool PlayerCombinations::insertFrame() {
  if (frame_ < 1 || frame_ >= kMaxFrames) return false;
  if (frames_[kMaxFrames].set) return false;  // the last frame would fall off
  // Rotating within the fixed bank moves every later frame up one and brings
  // the empty last frame round to just after this one, which takes a copy.
  // The frames are all the same size, so the copy reallocates nothing.
  std::rotate(frames_.begin() + frame_ + 1, frames_.begin() + kMaxFrames, frames_.end());
  frames_[static_cast<size_t>(frame_ + 1)] = frames_[static_cast<size_t>(frame_)];
  return true;
}

bool PlayerCombinations::deleteFrame() {
  if (frame_ < 1) return false;
  std::rotate(frames_.begin() + frame_, frames_.begin() + frame_ + 1, frames_.end());
  Registration& last = frames_[kMaxFrames];
  last.set = false;
  std::fill(last.drawn.begin(), last.drawn.end(), 0);
  const int used = std::max(lastUsedFrame(), 1);
  if (frame_ > used) frame_ = used;
  return true;
}

// ----------------------------------------------------------- persistence
//
//   counts <generals> <divisionals>
//   general <n> [key...]
//   divisional <division> <n> [key...]
//   frame <n> [key...]
//   generalname <n> <name to the end of the line>
//   divisionalname <division> <n> <name to the end of the line>
//   divisionallevel <division> <level> <n> [key...]            (levels 2 and up)
//   divisionallevelname <division> <level> <n> <name ...>      (levels 2 and up)
//
// The divisional lines are level 1's, so a file with one level is written as
// it always was.
//
// Keys are s<stop> and w<switch>, so a file survives an organ update that
// adds or reorders stops. A piston captured empty is written with no keys,
// which is different from not being written at all.

std::string PlayerCombinations::toText() const {
  std::ostringstream out;
  out << "counts " << generalCount_ << ' ' << divisionalCount_ << '\n';
  auto keys = [&](const Registration& r) {
    for (size_t i = 0; i < elements_.size(); ++i)
      if (r.drawn[i]) out << ' ' << keyOf(elements_[i]);
    out << '\n';
  };
  for (int n = 1; n <= kMaxGenerals; ++n)
    if (generals_[static_cast<size_t>(n)].set) {
      out << "general " << n;
      keys(generals_[static_cast<size_t>(n)]);
    }
  for (size_t d = 0; d < divisions_.size(); ++d)
    for (int n = 1; n <= kMaxDivisionals; ++n) {
      const auto& r = divisionals_[d * (kMaxDivisionals + 1) + static_cast<size_t>(n)];
      if (!r.set) continue;
      out << "divisional " << divisions_[d].divisionId << ' ' << n;
      keys(r);
    }
  for (size_t d = 0; d < divisions_.size(); ++d)
    for (int level = 2; level <= kMaxLevels; ++level)
      for (int n = 1; n <= kMaxDivisionals; ++n) {
        const auto& r = levelDivisionals_[(d * (kMaxLevels - 1) + static_cast<size_t>(level - 2)) *
                                              (kMaxDivisionals + 1) +
                                          static_cast<size_t>(n)];
        if (!r.set) continue;
        out << "divisionallevel " << divisions_[d].divisionId << ' ' << level << ' ' << n;
        keys(r);
      }
  for (int n = 1; n <= kMaxFrames; ++n)
    if (frames_[static_cast<size_t>(n)].set) {
      out << "frame " << n;
      keys(frames_[static_cast<size_t>(n)]);
    }
  for (int n = 1; n <= kCrescendoSteps; ++n)
    if (crescendo_[static_cast<size_t>(n)].set) {
      out << "crescendo " << n;
      keys(crescendo_[static_cast<size_t>(n)]);
    }
  // A line of its own: a file read by a build without reversibles keeps its counts.
  if (reversibleCount_ != 0) out << "reversiblecount " << reversibleCount_ << '\n';
  for (int n = 1; n <= kMaxReversibles; ++n)
    if (reversibles_[static_cast<size_t>(n)].set) {
      out << "reversible " << n;
      keys(reversibles_[static_cast<size_t>(n)]);
    }
  if (scopedCount_ != 0) out << "scopedcount " << scopedCount_ << '\n';
  for (int n = 1; n <= kMaxScoped; ++n) {
    if (scopes_[static_cast<size_t>(n)].set) {
      out << "scope " << n;
      keys(scopes_[static_cast<size_t>(n)]);
    }
    if (scoped_[static_cast<size_t>(n)].set) {
      out << "scoped " << n;
      keys(scoped_[static_cast<size_t>(n)]);
    }
  }
  for (size_t row = 0; row < scopedRowNames_.size(); ++row)
    if (!scopedRowNames_[row].empty()) out << "scopedrowname " << row << ' ' << scopedRowNames_[row] << '\n';
  for (int n = 1; n <= kMaxReversibles; ++n)
    if (!reversibleName(n).empty()) out << "reversiblename " << n << ' ' << reversibleName(n) << '\n';
  for (int n = 1; n <= kMaxScoped; ++n)
    if (!scopedName(n).empty()) out << "scopedname " << n << ' ' << scopedName(n) << '\n';
  for (int n = 1; n <= kMaxGenerals; ++n)
    if (!generalName(n).empty()) out << "generalname " << n << ' ' << generalName(n) << '\n';
  for (const auto& [key, name] : divisionalNames_) {
    const int at = key.second - 1;
    const int level = at / (kMaxDivisionals + 1) + 1;
    const int n = at % (kMaxDivisionals + 1) + 1;
    if (level == 1) out << "divisionalname " << key.first << ' ' << n << ' ' << name << '\n';
    else out << "divisionallevelname " << key.first << ' ' << level << ' ' << n << ' ' << name << '\n';
  }
  return out.str();
}

bool PlayerCombinations::fromText(const std::string& text) {
  clearAll();
  std::unordered_map<std::string, size_t> index;
  for (size_t i = 0; i < elements_.size(); ++i) index.emplace(keyOf(elements_[i]), i);

  bool ok = true;
  auto readKeys = [&](std::istringstream& ls, Registration& r) {
    r.set = true;
    std::fill(r.drawn.begin(), r.drawn.end(), 0);
    // A key this organ no longer has is dropped: it can never be recalled.
    std::string k;
    while (ls >> k) {
      const auto it = index.find(k);
      if (it != index.end()) r.drawn[it->second] = 1;
    }
  };
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::istringstream ls(line);
    std::string what;
    ls >> what;
    if (what == "counts") {
      int g = 0, d = 0;
      if (ls >> g >> d) {
        setGeneralCount(g);
        setDivisionalCount(d);
      } else {
        ok = false;
      }
    } else if (what == "general") {
      int n = 0;
      if (!(ls >> n) || n < 1 || n > kMaxGenerals) { ok = false; continue; }
      readKeys(ls, generals_[static_cast<size_t>(n)]);
    } else if (what == "divisional") {
      long long div = 0;
      int n = 0;
      if (!(ls >> div >> n) || n < 1 || n > kMaxDivisionals) { ok = false; continue; }
      const int d = divisionIndex(static_cast<Id>(div));
      if (d < 0) { ok = false; continue; }  // a division this organ lacks
      readKeys(ls, divisionals_[static_cast<size_t>(d) * (kMaxDivisionals + 1) +
                                static_cast<size_t>(n)]);
    } else if (what == "divisionallevel") {
      long long div = 0;
      int level = 0, n = 0;
      if (!(ls >> div >> level >> n) || level < 2 || level > kMaxLevels) { ok = false; continue; }
      Registration* r = slotOf(divisionIndex(static_cast<Id>(div)), level, n);
      if (r == nullptr) { ok = false; continue; }
      readKeys(ls, *r);
    } else if (what == "divisionallevelname") {
      long long div = 0;
      int level = 0, n = 0;
      if (!(ls >> div >> level >> n)) { ok = false; continue; }
      std::string name;
      std::getline(ls, name);
      setDivisionalNameAt(static_cast<Id>(div), level, n, name);
    } else if (what == "frame") {
      int n = 0;
      if (!(ls >> n) || n < 1 || n > kMaxFrames) { ok = false; continue; }
      readKeys(ls, frames_[static_cast<size_t>(n)]);
    } else if (what == "crescendo") {
      int n = 0;
      if (!(ls >> n) || n < 1 || n > kCrescendoSteps) { ok = false; continue; }
      readKeys(ls, crescendo_[static_cast<size_t>(n)]);
    } else if (what == "reversiblecount") {
      int n = 0;
      if (ls >> n) setReversibleCount(n);
      else ok = false;
    } else if (what == "reversible") {
      int n = 0;
      if (!(ls >> n) || n < 1 || n > kMaxReversibles) { ok = false; continue; }
      readKeys(ls, reversibles_[static_cast<size_t>(n)]);
    } else if (what == "scopedcount") {
      int n = 0;
      if (ls >> n) setScopedCount(n);
      else ok = false;
    } else if (what == "scope" || what == "scoped") {
      int n = 0;
      if (!(ls >> n) || n < 1 || n > kMaxScoped) { ok = false; continue; }
      readKeys(ls, (what == "scope" ? scopes_ : scoped_)[static_cast<size_t>(n)]);
    } else if (what == "scopedrowname") {
      int row = 0;
      if (!(ls >> row)) { ok = false; continue; }
      std::string name;
      std::getline(ls, name);
      setScopedRowName(row, name);
    } else if (what == "divisionalname") {
      long long div = 0;
      int n = 0;
      if (!(ls >> div >> n)) { ok = false; continue; }
      std::string name;
      std::getline(ls, name);
      setDivisionalName(static_cast<Id>(div), n, name);
    } else if (what == "reversiblename" || what == "scopedname") {
      int n = 0;
      if (!(ls >> n)) { ok = false; continue; }
      std::string name;
      std::getline(ls, name);
      if (what == "reversiblename") setReversibleName(n, name);
      else setScopedName(n, name);
    } else if (what == "generalname") {
      int n = 0;
      if (!(ls >> n) || n < 1 || n > kMaxGenerals) { ok = false; continue; }
      std::string name;
      std::getline(ls, name);
      setGeneralName(n, name);
    } else {
      ok = false;
    }
  }
  return ok;
}

} // namespace mp

namespace mp {

std::vector<PlayerCombinations::Suggestion> PlayerCombinations::suggestRegistrations(
    const std::vector<Element>& elements, const std::function<int(Id)>& keyboardOf,
    const std::function<bool(Id)>& isTremulant) {
  const size_t n = elements.size();
  std::vector<StopTraits> traits(n);
  std::map<Id, int> stopsIn;  // manual division: its stops
  std::vector<char> kept(n, 0);
  Id pedal = 0;
  for (size_t i = 0; i < n; ++i) {
    const Element& e = elements[i];
    if (e.kind != ElementKind::Stop) continue;
    traits[i] = stopTraits(e.name);
    if (traits[i].family == ToneFamily::Unknown) kept[i] = 1;
    const int kb = keyboardOf ? keyboardOf(e.divisionId) : -1;
    if (kb == 0) pedal = e.divisionId;
    else ++stopsIn[e.divisionId];
  }
  Id main = 0;
  int most = 0;
  for (const auto& [div, count] : stopsIn)
    if (count > most) {
      most = count;
      main = div;
    }
  if (main == 0) return {};

  const auto near = [](double a, double b) { return a > 0.0 && std::abs(a - b) < 0.05; };
  const auto isFlute = [](ToneFamily f) { return f == ToneFamily::StoppedFlute || f == ToneFamily::OpenFlute; };
  // The first stop of a division that fits, preferring stopped flutes: the
  // softest of a kind is most often the first on the list.
  const auto firstOf = [&](Id div, const std::function<bool(const StopTraits&)>& fits) -> int {
    int best = -1;
    for (size_t i = 0; i < n; ++i) {
      if (elements[i].kind != ElementKind::Stop || elements[i].divisionId != div || !fits(traits[i])) continue;
      if (best < 0) best = static_cast<int>(i);
      if (traits[i].family == ToneFamily::StoppedFlute && traits[static_cast<size_t>(best)].family != ToneFamily::StoppedFlute)
        best = static_cast<int>(i);
    }
    return best;
  };
  const auto allOf = [&](Id div, const std::function<bool(const StopTraits&)>& fits, std::vector<char>& drawn) {
    for (size_t i = 0; i < n; ++i)
      if (elements[i].kind == ElementKind::Stop && (div == 0 || elements[i].divisionId == div) && fits(traits[i]))
        drawn[i] = 1;
  };
  const auto draw = [](int i, std::vector<char>& drawn) {
    if (i >= 0) drawn[static_cast<size_t>(i)] = 1;
  };
  std::vector<Id> others;  // the manuals but the main one, in division order
  for (const auto& [div, count] : stopsIn)
    if (div != main) others.push_back(div);
  const Id soft = others.empty() ? main : others.front();

  std::vector<Suggestion> out;
  std::vector<char> drawn(n, 0);
  // PP
  draw(firstOf(soft, [&](const StopTraits& t) { return t.family == ToneFamily::StoppedFlute && near(t.footage, 8); }),
       drawn);
  if (std::none_of(drawn.begin(), drawn.end(), [](char c) { return c != 0; }))
    draw(firstOf(soft, [&](const StopTraits& t) { return isFlute(t.family) && near(t.footage, 8); }), drawn);
  if (pedal != 0) draw(firstOf(pedal, [&](const StopTraits& t) { return isFlute(t.family) && near(t.footage, 16); }), drawn);
  out.push_back({"PP", drawn, kept});
  // P
  draw(firstOf(main, [&](const StopTraits& t) { return isFlute(t.family) && near(t.footage, 8); }), drawn);
  if (pedal != 0) draw(firstOf(pedal, [&](const StopTraits& t) { return isFlute(t.family) && near(t.footage, 8); }), drawn);
  out.push_back({"P", drawn, kept});
  // MF
  draw(firstOf(main, [&](const StopTraits& t) { return t.family == ToneFamily::Principal && near(t.footage, 8); }), drawn);
  draw(firstOf(main, [&](const StopTraits& t) { return isFlute(t.family) && near(t.footage, 4); }), drawn);
  for (Id div : others)
    draw(firstOf(div, [&](const StopTraits& t) {
           return (t.family == ToneFamily::Principal || isFlute(t.family)) && near(t.footage, 4);
         }),
         drawn);
  if (pedal != 0)
    draw(firstOf(pedal, [&](const StopTraits& t) { return t.family == ToneFamily::Principal && near(t.footage, 8); }),
         drawn);
  out.push_back({"MF", drawn, kept});
  // F: the principal chorus, 8' to 2', on every manual; the pedal's 16'.
  for (const auto& [div, count] : stopsIn)
    allOf(div, [&](const StopTraits& t) {
      return t.family == ToneFamily::Principal && (near(t.footage, 8) || near(t.footage, 4) || near(t.footage, 2));
    }, drawn);
  if (pedal != 0)
    allOf(pedal, [&](const StopTraits& t) {
      return (t.family == ToneFamily::Principal || isFlute(t.family)) && near(t.footage, 16);
    }, drawn);
  out.push_back({"F", drawn, kept});
  // Plein jeu: the mixtures and the principals' mutations, 16' principals.
  allOf(0, [&](const StopTraits& t) {
    return t.family == ToneFamily::Mixture || t.family == ToneFamily::Mutation ||
           (t.family == ToneFamily::Principal && near(t.footage, 16));
  }, drawn);
  out.push_back({"Plein jeu", drawn, kept});
  // Tutti: every stop but celestes and percussion, every coupler.
  std::vector<char> tutti(n, 0);
  for (size_t i = 0; i < n; ++i) {
    const Element& e = elements[i];
    if (e.kind == ElementKind::Stop)
      tutti[i] = traits[i].family != ToneFamily::Celeste && traits[i].family != ToneFamily::Percussion;
    else
      tutti[i] = !e.bassOrMelody && !e.unisonOff && !e.selects && !(isTremulant && isTremulant(e.id));
  }
  out.push_back({"Tutti", tutti, kept});
  return out;
}

}  // namespace mp
