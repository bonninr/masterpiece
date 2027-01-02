#include "ControlModel.h"

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_control/ConsoleProfile.h"
#include "../mp_core/Temperament.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <variant>

namespace mp::api {

namespace {

template <typename Map>
std::vector<int64_t> sortedIds(const Map& m) {
  std::vector<int64_t> ids;
  ids.reserve(m.size());
  for (const auto& [id, v] : m) {
    (void)v;
    ids.push_back(static_cast<int64_t>(id));
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

juce::String text(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }

// An output as the mixer names it: the player's name, or "Output" and its
// number, as the Outputs tab shows it.
juce::String outputName(const MasterpieceProcessor& proc, int denseIndex) {
  const BusId id = proc.mixBusAt(denseIndex);
  if (const MixerBus* b = proc.mixer().bus(id); b != nullptr && !b->name.empty()) return text(b->name);
  return "Output " + juce::String(id.value);
}

// A name as a player reads it: sets mark a helper with "__" and often a short
// tag after it ("__Img_14. GO  Principale 8"); both go, and doubled spaces.
std::string readable(const std::string& raw) {
  std::string n = raw;
  if (n.rfind("__", 0) == 0) {
    n.erase(0, n.find_first_not_of('_'));
    const auto cut = n.find('_');
    if (cut != std::string::npos && cut > 0 && cut < 8 && n.substr(0, cut).find(' ') == std::string::npos)
      n.erase(0, cut + 1);
  }
  std::string out;
  for (char c : n)
    if (!(c == ' ' && !out.empty() && out.back() == ' ')) out += c;
  return out;
}

}  // namespace

ControlModel::ControlModel(MasterpieceProcessor& p) : proc_(p) {}

int ControlModel::session() { return proc_.organLoads(); }

bool ControlModel::ensure(Error& error) {
  if (proc_.organLoading()) {
    error = Error::Busy;
    return false;
  }
  if (builtFor_ != proc_.organLoads()) rebuild();
  listDivisionals();
  error = Error::None;
  return true;
}

// The organs are the player's favourites, not the loaded organ's: there with
// no organ loaded and while one loads.
bool ControlModel::ensureFor(Type type, Error& error) {
  if (type == Type::Organ) {
    error = Error::None;
    return true;
  }
  return ensure(error);
}

juce::File ControlModel::organFile(int index) const {
  const auto& f = proc_.favourites().organs.at(index + 1);
  return f.empty() ? juce::File() : juce::File(text(f.target));
}

void ControlModel::rebuild() {
  builtFor_ = proc_.organLoads();
  const OrganModel& m = proc_.organModel();
  switches_.clear();
  controls_.clear();
  divisions_.clear();
  keyboards_.clear();
  divisionals_.clear();
  divisionalsListed_ = 0;
  keysSent_.clear();
  temperaments_.clear();
  ranks_.clear();
  switchIndex_.clear();
  pipes_.clear();
  enclosures_.clear();
  tremulants_.clear();
  windchests_.clear();

  for (int64_t id : sortedIds(m.divisions)) {
    const auto& d = m.divisions.at(static_cast<Id>(id));
    divisions_.push_back({id, d.name, -1});
  }

  // What each switch the player moves does: the stops, couplers and
  // tremulants it reaches through the organ's wiring.
  std::unordered_map<int64_t, Role> roles;
  std::unordered_map<int64_t, int64_t> stopOf;  // player switch -> a stop it draws
  // The knob drawn for an undrawn switch no wiring joins to it. Friesach works
  // each stop from a "DelayedStop: N" switch, paired with its knob by name:
  // moved alone, that switch left the knob on the console as it was, and a
  // knob pulled there never showed here (#1786).
  std::unordered_map<Id, Id> knobOf;
  // Of several stops on one knob the first by number names it, on every system.
  const std::vector<int64_t> stopIds = sortedIds(m.stops);
  for (const int64_t id : stopIds) {
    const Id stopId = static_cast<Id>(id);
    const Stop& stop = m.stops.at(stopId);
    if (stop.controllingSwitchId == 0) continue;
    const Id wired = proc_.playerSwitchFor(stop.controllingSwitchId);
    if (const Id knob = proc_.stopKnobFor(stopId); knob != 0 && knob != wired) knobOf.emplace(wired, knob);
  }
  const auto playerKnob = [&](Id sw) {
    const Id wired = proc_.playerSwitchFor(sw);
    const auto it = knobOf.find(wired);
    return static_cast<int64_t>(it == knobOf.end() ? wired : it->second);
  };
  for (const int64_t id : stopIds) {
    const Id stopId = static_cast<Id>(id);
    if (m.stops.at(stopId).controllingSwitchId == 0) continue;
    const auto top = static_cast<int64_t>(proc_.stopKnobFor(stopId));
    roles[top] = Role::Stop;
    stopOf.emplace(top, id);
  }
  for (const auto& [tid, trem] : m.tremulants) {
    (void)tid;
    if (trem.controllingSwitchId == 0) continue;
    const auto top = playerKnob(trem.controllingSwitchId);
    if (!roles.count(top)) roles[top] = Role::Tremulant;
  }
  // A coupler is no object of its own in the organ file: it is the switch a
  // key action waits on. It belongs where the keys are played that it
  // couples from, as on a console: a tirasse with the pedal. A manual that
  // plays two divisions, as Caen's do, has it in its first one.
  std::unordered_map<int64_t, int64_t> couplerInto;  // player switch -> division id
  auto noteCoupler = [&](const KeyAction& a) {
    if (a.conditionSwitchId == 0) return;
    const auto top = playerKnob(a.conditionSwitchId);
    if (roles.count(top)) return;
    roles[top] = Role::Coupler;
    couplerInto.emplace(top, a.sourceKeyboard != 0
                                 ? static_cast<int64_t>(keyboardDivision(m, static_cast<Id>(a.sourceKeyboard)))
                                 : static_cast<int64_t>(a.sourceDivision));
  };
  for (const auto& a : m.keyActions) noteCoupler(a);
  for (const int64_t did : sortedIds(m.divisions))
    for (const auto& a : m.divisions.at(static_cast<Id>(did)).keyActions) noteCoupler(a);

  // What the console shows. A large set has thousands of switches the player
  // never touches -- pallets, noises, the wiring between drawn knobs -- so an
  // organ with console pictures lists its stops, couplers and tremulants and
  // whatever else is drawn and can be clicked. One with no pictures lists
  // every switch the player could move.
  bool anyDrawn = false;
  for (const auto& [sid, s] : m.switches)
    if (s.dispInstanceId != 0) anyDrawn = true;

  // The combination a piston fires: its own, or the one whose switch it
  // engages through the wiring, a few links on at most.
  std::unordered_map<Id, std::vector<Id>> engages;
  for (const auto& l : m.switchLinkages)
    if (l.conditionSwitchId == 0 && l.sourceWhenEngaged && (l.engageAction == 1 || l.engageAction == 4))
      engages[l.sourceSwitchId].push_back(l.destSwitchId);
  auto combinationWorkedBy = [&](Id start) -> Id {
    std::vector<Id> level{start};
    std::unordered_set<Id> seen{start};
    for (int depth = 0; depth < 4 && !level.empty(); ++depth) {
      std::vector<Id> next;
      for (Id at : level) {
        if (const Id combo = proc_.combinations().combinationForSwitch(at); combo != 0) return combo;
        if (const auto it = engages.find(at); it != engages.end())
          for (Id d : it->second)
            if (seen.insert(d).second) next.push_back(d);
      }
      level = std::move(next);
    }
    return 0;
  };

  for (int64_t id : sortedIds(m.switches)) {
    const Id sid = static_cast<Id>(id);
    // A key drawn as a switch is a key: notes travel over MIDI.
    if (m.keyboardKeys.count(sid)) continue;
    // Only the switch the player moves; one the wiring drives follows it.
    if (proc_.playerSwitchFor(sid) != sid) continue;
    const Switch& s = m.switches.at(sid);
    const bool musical = roles.count(id) > 0 || s.isCoupler || s.isTremulant;
    SwitchEntry e;
    // Every switch is reachable; `console` marks what the console shows.
    // "__" is how sets mark a helper the player never sees as such: the click
    // target behind a drawn knob ("__Img_14. GO  Principale 8"), a jamb page's
    // copy. The switch it works is shown in its place.
    e.console = musical || !anyDrawn || (s.dispInstanceId != 0 && s.clickable && s.name.rfind("__", 0) != 0);
    e.id = id;
    e.name = readable(s.name);
    e.latching = s.latching;
    if (auto it = roles.find(id); it != roles.end()) e.role = it->second;
    else if (s.isCoupler) e.role = Role::Coupler;
    else if (s.isTremulant) e.role = Role::Tremulant;
    else if (!s.latching) e.role = Role::Piston;
    if (auto it = couplerInto.find(id); it != couplerInto.end() && e.role == Role::Coupler)
      e.division = divisionIndex(it->second);
    // A divisional piston belongs to its division, when the organ says which:
    // Wildervank names every division's pistons 1 to 5 and C (#572). The
    // piston on the panel can work the combination's own switch through the
    // wiring, so that is followed too.
    if (e.role == Role::Piston)
      if (const Id combo = combinationWorkedBy(sid); combo != 0)
        if (const auto c = m.combinations.find(combo); c != m.combinations.end() && c->second.divisionId != 0)
          e.division = divisionIndex(static_cast<int64_t>(c->second.divisionId));
    if (auto it = stopOf.find(id); it != stopOf.end()) {
      const Stop& stop = m.stops.at(static_cast<Id>(it->second));
      e.division = divisionIndex(static_cast<int64_t>(stop.divisionId));
      e.available = !proc_.stopLocked(stop.stopId);
      // A stop's switch is named as the stop, as the stop list names it: the
      // switch's own name can be an internal one, as Friesach's
      // "DelayedStop: 12" for its Principal 8'.
      if (!stop.name.empty()) e.name = readable(stop.name);
    }
    switchIndex_[id] = static_cast<int>(switches_.size());
    switches_.push_back(std::move(e));
  }

  // The same for the shoes and wheels: those drawn and clickable, or every one
  // the player could move on an organ with no pictures.
  bool anyControlDrawn = false;
  for (const auto& [cid, c] : m.continuousControls)
    if (c.imageSetInstanceId != 0) anyControlDrawn = true;
  for (int64_t id : sortedIds(m.continuousControls)) {
    const Id cid = static_cast<Id>(id);
    if (proc_.playerControlFor(cid) != cid) continue;
    const ContinuousControl& c = m.continuousControls.at(cid);
    controls_.push_back({id, readable(c.name), -1,
                         !anyControlDrawn || (c.imageSetInstanceId != 0 && c.clickable)});
  }
  for (int64_t id : sortedIds(m.keyboards)) keyboards_.push_back({id, m.keyboards.at(static_cast<Id>(id)).name, -1});
  for (int64_t id : sortedIds(m.ranks)) ranks_.push_back({id, readable(m.ranks.at(static_cast<Id>(id)).name), -1});
  for (size_t r = 0; r < ranks_.size(); ++r) {
    std::vector<PipeEntry> rankPipes;
    for (const Pipe& p : m.ranks.at(static_cast<Id>(ranks_[r].id)).pipes)
      rankPipes.push_back({static_cast<int64_t>(p.pipeId), static_cast<int>(r), p.midiNote});
    std::sort(rankPipes.begin(), rankPipes.end(), [](const PipeEntry& a, const PipeEntry& b) { return a.key < b.key; });
    pipes_.insert(pipes_.end(), rankPipes.begin(), rankPipes.end());
  }
  for (int64_t id : sortedIds(m.enclosures)) {
    const Enclosure& e = m.enclosures.at(static_cast<Id>(id));
    enclosures_.push_back({id, static_cast<int64_t>(proc_.playerControlFor(e.continuousControlId)), readable(e.name)});
  }
  for (int64_t id : sortedIds(m.tremulants)) {
    const Tremulant& t = m.tremulants.at(static_cast<Id>(id));
    const int64_t sw = t.controllingSwitchId != 0 ? playerKnob(t.controllingSwitchId) : 0;
    tremulants_.push_back({id, sw, readable(t.name), juce::roundToInt(proc_.tremulantRate(static_cast<Id>(id)) * 100.0),
                           juce::roundToInt(t.depthPercent * 10.0)});
  }
  for (int64_t id : sortedIds(m.wind)) windchests_.push_back({id, readable(m.wind.at(static_cast<Id>(id)).name), -1});

  temperaments_.push_back("");
  for (const auto& t : temperamentLibrary()) temperaments_.push_back(t.name);
}

// The divisional pistons, division by division. Those added since the organ
// was loaded go to the end, so the indices a client holds stay right.
void ControlModel::listDivisionals() {
  const auto& player = proc_.playerCombinations();
  const int now = player.divisionalCount();
  if (now <= divisionalsListed_) return;
  for (const auto& d : player.divisions())
    for (int n = divisionalsListed_ + 1; n <= now; ++n)
      divisionals_.push_back({static_cast<int64_t>(d.divisionId), d.name, n});
  divisionalsListed_ = now;
}

int ControlModel::divisionIndex(int64_t divisionId) const {
  for (size_t i = 0; i < divisions_.size(); ++i)
    if (divisions_[i].id == divisionId) return static_cast<int>(i);
  return -1;
}

int ControlModel::count(Type type) {
  Error e;
  if (!ensureFor(type, e)) return 0;
  switch (type) {
    case Type::Program: return kProgramCount;
    case Type::Switch: return static_cast<int>(switches_.size());
    case Type::Control: return static_cast<int>(controls_.size());
    case Type::Division: return static_cast<int>(divisions_.size());
    case Type::Keyboard: return static_cast<int>(keyboards_.size());
    case Type::General: return proc_.playerCombinations().generalCount();
    case Type::Divisional: return static_cast<int>(divisionals_.size());
    case Type::Eqpreset: return static_cast<int>(proc_.voicingEqPresets().all().size());
    case Type::Temperament: return static_cast<int>(temperaments_.size());
    case Type::Command: return kCommandCount;
    case Type::Rank: return static_cast<int>(ranks_.size());
    case Type::Note: return static_cast<int>(keyboards_.size()) * 128;
    case Type::Pipe: return static_cast<int>(pipes_.size());
    case Type::Enclosure: return static_cast<int>(enclosures_.size());
    case Type::Tremulant: return static_cast<int>(tremulants_.size());
    case Type::Windchest: return static_cast<int>(windchests_.size());
    case Type::Route: return static_cast<int>(ranks_.size());
    case Type::Brightness:
    case Type::Bass:
    case Type::Pan:
    case Type::Width: return static_cast<int>(ranks_.size() + divisions_.size());
    case Type::Pair: return juce::jmin(proc_.mixBusCount(), LiveLevels::kMaxPairs);
    case Type::Ranklevel: return static_cast<int>(ranks_.size());
    case Type::Mute:
    case Type::Solo: return stripCount();
    case Type::Organ: return kFavouriteSlots;
  }
  return 0;
}

int ControlModel::controlIndex(int64_t controlId) const {
  for (size_t i = 0; i < controls_.size(); ++i)
    if (controls_[i].id == controlId) return static_cast<int>(i);
  return -1;
}

int ControlModel::valueOf(Type type, int index) {
  const auto& player = proc_.playerCombinations();
  switch (type) {
    case Type::Program: return programValue(static_cast<ProgramProp>(index));
    case Type::Switch: return proc_.shownSwitchEngaged(static_cast<Id>(switches_[static_cast<size_t>(index)].id)) ? 1 : 0;
    case Type::Control: return proc_.continuousControlValue(static_cast<Id>(controls_[static_cast<size_t>(index)].id));
    case Type::General: return player.litGeneral() == index + 1 ? 1 : 0;
    case Type::Divisional: {
      const auto& d = divisionals_[static_cast<size_t>(index)];
      return player.litDivisional(static_cast<Id>(d.id)) == d.division ? 1 : 0;
    }
    case Type::Eqpreset: {
      const auto all = proc_.voicingEqPresets().all();
      return proc_.currentVoicingEqPreset() == all[static_cast<size_t>(index)].id ? 1 : 0;
    }
    case Type::Temperament:
      return proc_.temperamentChoice() == temperaments_[static_cast<size_t>(index)] ? 1 : 0;
    case Type::Rank:
      return juce::roundToInt(proc_.voicing().live().rank(static_cast<Id>(ranks_[static_cast<size_t>(index)].id)).gainDb * 10.0f);
    case Type::Note:
      return proc_.keyDownOnKeyboard(static_cast<Id>(keyboards_[static_cast<size_t>(index / 128)].id), index % 128) ? 1 : 0;
    case Type::Pipe:
      return juce::roundToInt(proc_.voicing().live().pipe(static_cast<Id>(pipes_[static_cast<size_t>(index)].id)).gainDb * 10.0f);
    case Type::Enclosure: {
      const auto c = enclosures_[static_cast<size_t>(index)].controlId;
      return c != 0 ? proc_.continuousControlValue(static_cast<Id>(c)) : 127;
    }
    case Type::Tremulant: {
      const auto sw = tremulants_[static_cast<size_t>(index)].switchId;
      return sw != 0 && proc_.shownSwitchEngaged(static_cast<Id>(sw)) ? 1 : 0;
    }
    case Type::Brightness: return juce::roundToInt(eqVoicing(index).brightnessDb * 10.0f);
    case Type::Bass: return juce::roundToInt(eqVoicing(index).bassDb * 10.0f);
    case Type::Pan: return juce::roundToInt(eqVoicing(index).balance * 100.0f);
    case Type::Width: return juce::roundToInt(eqVoicing(index).width * 100.0f);
    case Type::Division:
      return proc_.liveDivisionLevel(proc_.liveDivisionIndexOf(static_cast<Id>(divisions_[static_cast<size_t>(index)].id)));
    case Type::Pair: return proc_.livePairLevel(index);
    case Type::Mute:
    case Type::Solo: {
      const StripRef s = stripAt(index);
      const auto strip = static_cast<LiveLevels::Strip>(s.strip);
      return (type == Type::Mute ? proc_.liveMuted(strip, s.index) : proc_.liveSoloed(strip, s.index)) ? 1 : 0;
    }
    case Type::Ranklevel:
      return proc_.liveRankLevel(proc_.liveRankIndexOf(static_cast<Id>(ranks_[static_cast<size_t>(index)].id)));
    case Type::Route: {
      // The outputs as the mixer lists them, from 1, then the speaker groups.
      // A rank with no route of its own plays where the default sends it.
      const auto dest = proc_.mixer().destinationOf(static_cast<Id>(ranks_[static_cast<size_t>(index)].id));
      if (std::holds_alternative<BusId>(dest)) {
        for (int i = 0; i < proc_.mixBusCount(); ++i)
          if (proc_.mixBusAt(i) == std::get<BusId>(dest)) return i + 1;
      } else {
        const auto& groups = proc_.mixer().groups;
        for (size_t g = 0; g < groups.size(); ++g)
          if (groups[g].groupId == std::get<int>(dest)) return proc_.mixBusCount() + static_cast<int>(g) + 1;
      }
      return 1;
    }
    case Type::Windchest: {
      const auto id = static_cast<Id>(windchests_[static_cast<size_t>(index)].id);
      const double nominal = proc_.wind().nominalFor(id);
      return nominal > 0.0 ? juce::roundToInt(proc_.wind().pressureFor(id) / nominal * 1000.0) : 1000;
    }
    case Type::Organ: {
      // The loaded organ, by the path its favourite holds; not while another loads.
      const juce::File f = organFile(index);
      return f != juce::File() && !proc_.organLoading() && f == proc_.loadedOrganFile() ? 1 : 0;
    }
    default:
      return 0;
  }
}

int ControlModel::programValue(ProgramProp prop) {
  switch (prop) {
    case ProgramProp::Session: return proc_.organLoads();
    case ProgramProp::OrganState:
      return proc_.organLoading() ? 1 : (proc_.loadedOrganFile() == juce::File() ? 0 : 2);
    case ProgramProp::LoadProgress: {
      const auto& lp = proc_.loadProgress();
      const int total = lp.total.load();
      return proc_.organLoading() ? (total > 0 ? lp.done.load() * 1000 / total : 0) : 1000;
    }
    case ProgramProp::MasterGain: {
      const auto* g = proc_.apvts().getRawParameterValue("masterGain");
      const float gain = g != nullptr ? g->load() : 1.0f;
      return juce::roundToInt(juce::Decibels::gainToDecibels(gain, -40.0f) * 10.0f);
    }
    case ProgramProp::Transpose: return proc_.transpose();
    case ProgramProp::Temperament: {
      for (size_t i = 0; i < temperaments_.size(); ++i)
        if (temperaments_[i] == proc_.temperamentChoice()) return static_cast<int>(i);
      return 0;
    }
    // The number the player sees, from 000; before the first frame reads 0 too.
    case ProgramProp::StepperFrame:
      return PlayerCombinations::shownNumber(std::max(proc_.playerCombinations().frame(), 1));
    case ProgramProp::Setter: return proc_.captureMode() ? 1 : 0;
    case ProgramProp::EqOn: return proc_.voicingEq().on ? 1 : 0;
    case ProgramProp::EqPreset: {
      const int id = proc_.currentVoicingEqPreset();
      const auto all = proc_.voicingEqPresets().all();
      for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == id) return static_cast<int>(i);
      return -1;
    }
    case ProgramProp::Polyphony: return proc_.polyphonyLimit();
    case ProgramProp::SoundingVoices: return proc_.soundingVoices();
    case ProgramProp::LateBlocks: return static_cast<int>(std::min<int64_t>(proc_.lateBlocksTotal(), 2097151));
    case ProgramProp::RealtimeThreads: return proc_.realtimeThreads() ? 1 : 0;
    case ProgramProp::MidiRecorder: return proc_.recorder().isRecording() ? 1 : 0;
    case ProgramProp::AudioRecorder: return proc_.audioRecorder().isRecording() ? 1 : 0;
    case ProgramProp::Metronome: return proc_.metronome().enabled() ? 1 : 0;
    case ProgramProp::MetronomeTempo: return juce::roundToInt(proc_.metronome().tempo());
    case ProgramProp::RoomOn: return proc_.convolver().enabled() ? 1 : 0;
    case ProgramProp::RoomWet: return juce::roundToInt(proc_.convolver().mix() * 100.0f);
    case ProgramProp::PipeDetune: return juce::roundToInt(proc_.pipeDetuneCents() * 10.0f);
    case ProgramProp::WindSway: return juce::roundToInt(proc_.windSwayCents() * 10.0f);
    case ProgramProp::PipeDrift: return juce::roundToInt(proc_.pipeDriftCents() * 10.0f);
    case ProgramProp::SparseLoading: return proc_.sparseEvery();
    case ProgramProp::PedalCombinationsCoupled: return proc_.pedalCombinationsCoupled() ? 1 : 0;
    case ProgramProp::AttackDb: return juce::roundToInt(proc_.attackDb() * 10.0f);
    case ProgramProp::AttackMs: return proc_.attackMs();
  }
  return 0;
}

juce::var ControlModel::object(Type type, int index) {
  auto* o = new juce::DynamicObject();
  juce::var v(o);
  o->setProperty("index", index);
  const TypeInfo* info = typeInfo(type);
  switch (type) {
    case Type::Switch: {
      const auto& s = switches_[static_cast<size_t>(index)];
      o->setProperty("name", text(s.name));
      o->setProperty("odfId", static_cast<juce::int64>(s.id));
      o->setProperty("role", juce::String(std::string(kRoleNames[static_cast<int>(s.role)])));
      o->setProperty("latching", s.latching);
      o->setProperty("division", s.division);
      o->setProperty("available", s.available);
      o->setProperty("console", s.console);
      break;
    }
    case Type::Control: {
      const auto& c = controls_[static_cast<size_t>(index)];
      o->setProperty("name", text(c.name));
      o->setProperty("odfId", static_cast<juce::int64>(c.id));
      o->setProperty("console", c.console);
      break;
    }
    case Type::Division:
      o->setProperty("name", text(divisions_[static_cast<size_t>(index)].name));
      o->setProperty("odfId", static_cast<juce::int64>(divisions_[static_cast<size_t>(index)].id));
      break;
    case Type::Keyboard: {
      const auto& k = keyboards_[static_cast<size_t>(index)];
      o->setProperty("name", text(k.name));
      o->setProperty("odfId", static_cast<juce::int64>(k.id));
      o->setProperty("channel", proc_.channelForKeyboard(static_cast<Id>(k.id)));
      break;
    }
    case Type::General: {
      // The number, then the player's name for it when there is one:
      // "3 Tutti". A client reading the number keeps it first.
      {
        const juce::String own(juce::CharPointer_UTF8(proc_.playerCombinations().generalName(index + 1).c_str()));
        o->setProperty("name", own.isEmpty() ? juce::String(index + 1) : juce::String(index + 1) + " " + own);
      }
      o->setProperty("set", proc_.playerCombinations().generalSet(index + 1));
      // A piston never set holds nothing, though pressed it cancels.
      std::vector<PlayerCombinations::Change> changes;
      if (proc_.playerCombinations().generalSet(index + 1))
        proc_.playerCombinations().recallGeneral(index + 1, changes);
      o->setProperty("holds", holds(changes));
      break;
    }
    case Type::Divisional: {
      const auto& d = divisionals_[static_cast<size_t>(index)];
      o->setProperty("name", text(d.name) + " " + juce::String(d.division));
      o->setProperty("division", divisionIndex(d.id));
      o->setProperty("set", proc_.playerCombinations().divisionalSet(static_cast<Id>(d.id), d.division));
      std::vector<PlayerCombinations::Change> changes;
      if (proc_.playerCombinations().divisionalSet(static_cast<Id>(d.id), d.division))
        proc_.playerCombinations().recallDivisional(static_cast<Id>(d.id), d.division, changes);
      o->setProperty("holds", holds(changes));
      break;
    }
    case Type::Eqpreset: {
      const auto all = proc_.voicingEqPresets().all();
      const auto& p = all[static_cast<size_t>(index)];
      o->setProperty("name", text(p.name));
      o->setProperty("own", !p.factory());
      break;
    }
    case Type::Temperament: {
      const auto& t = temperaments_[static_cast<size_t>(index)];
      o->setProperty("name", t.empty() ? juce::String("Organ's own") : text(t));
      break;
    }
    case Type::Command:
      o->setProperty("name", juce::String(std::string(kCommandNames[index])));
      break;
    case Type::Rank: {
      const auto& r = ranks_[static_cast<size_t>(index)];
      o->setProperty("name", text(r.name));
      o->setProperty("odfId", static_cast<juce::int64>(r.id));
      o->setProperty("tuning", juce::roundToInt(proc_.voicing().live().rank(static_cast<Id>(r.id)).tuningCents * 10.0f));
      // Where its main perspective plays; the routing itself is the Mixer tab's.
      const auto dest = proc_.mixer().destinationOf(static_cast<Id>(r.id));
      o->setProperty("bus", std::holds_alternative<BusId>(dest) ? static_cast<int>(std::get<BusId>(dest).value) : -1);
      break;
    }
    case Type::Pipe: {
      static const char* kPipeNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
      const auto& p = pipes_[static_cast<size_t>(index)];
      o->setProperty("name", text(ranks_[static_cast<size_t>(p.rank)].name) + " " + kPipeNames[((p.key % 12) + 12) % 12] +
                                 juce::String(p.key / 12 - 1));
      o->setProperty("rank", p.rank);
      o->setProperty("key", p.key);
      o->setProperty("tuning", juce::roundToInt(proc_.voicing().live().pipe(static_cast<Id>(p.id)).tuningCents * 10.0f));
      break;
    }
    case Type::Enclosure: {
      const auto& e = enclosures_[static_cast<size_t>(index)];
      o->setProperty("name", text(e.name));
      o->setProperty("odfId", static_cast<juce::int64>(e.id));
      o->setProperty("control", controlIndex(e.controlId));
      break;
    }
    case Type::Tremulant: {
      const auto& t = tremulants_[static_cast<size_t>(index)];
      o->setProperty("name", text(t.name));
      o->setProperty("odfId", static_cast<juce::int64>(t.id));
      o->setProperty("rate", t.rate);
      o->setProperty("depth", t.depth);
      break;
    }
    case Type::Route: {
      o->setProperty("name", text(ranks_[static_cast<size_t>(index)].name));
      o->setProperty("rank", index);
      // Where it plays, by the name the mixer gives it.
      const int to = valueOf(Type::Route, index);
      const int outputs = proc_.mixBusCount();
      const auto& groups = proc_.mixer().groups;
      if (to <= outputs)
        o->setProperty("to", outputName(proc_, to - 1));
      else if (static_cast<size_t>(to - outputs - 1) < groups.size())
        o->setProperty("to", "Speaker group " + juce::String(groups[static_cast<size_t>(to - outputs - 1)].groupId));
      break;
    }
    case Type::Ranklevel:
      o->setProperty("name", text(ranks_[static_cast<size_t>(index)].name));
      o->setProperty("rank", index);
      break;
    case Type::Brightness:
    case Type::Bass:
    case Type::Pan:
    case Type::Width:
      if (index < static_cast<int>(ranks_.size())) {
        o->setProperty("name", text(ranks_[static_cast<size_t>(index)].name));
        o->setProperty("rank", index);
      } else {
        const int d = index - static_cast<int>(ranks_.size());
        o->setProperty("name", text(divisions_[static_cast<size_t>(d)].name));
        o->setProperty("division", d);
      }
      break;
    case Type::Pair:
      o->setProperty("name", outputName(proc_, index));
      break;
    case Type::Mute:
    case Type::Solo: {
      const int ranks = static_cast<int>(ranks_.size());
      const int divisions = static_cast<int>(divisions_.size());
      const int groups = proc_.liveGroupCount();
      if (index < ranks) {
        o->setProperty("name", text(ranks_[static_cast<size_t>(index)].name));
        o->setProperty("rank", index);
      } else if (index < ranks + divisions) {
        o->setProperty("name", text(divisions_[static_cast<size_t>(index - ranks)].name));
        o->setProperty("division", index - ranks);
      } else if (const int g = index - ranks - divisions; g < groups) {
        const auto& names = proc_.liveGroupNames();
        o->setProperty("name", static_cast<size_t>(g) < names.size() ? text(names[static_cast<size_t>(g)])
                                                                      : "Group " + juce::String(g + 1));
      } else {
        o->setProperty("name", outputName(proc_, index - ranks - divisions - groups));
      }
      break;
    }
    case Type::Windchest:
      o->setProperty("name", text(windchests_[static_cast<size_t>(index)].name));
      o->setProperty("odfId", static_cast<juce::int64>(windchests_[static_cast<size_t>(index)].id));
      break;
    case Type::Note: {
      static const char* kNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
      const int note = index % 128;
      o->setProperty("name", text(keyboards_[static_cast<size_t>(index / 128)].name) + " " + kNames[note % 12] +
                                 juce::String(note / 12 - 1));
      break;
    }
    case Type::Organ:
      // The name the player gave it; its path stays on this computer.
      o->setProperty("name", text(proc_.favourites().organs.at(index + 1).name));
      break;
    case Type::Program:
      break;
  }
  if (info != nullptr && info->hasValue) o->setProperty("value", valueOf(type, index));
  return v;
}

// What a recall would draw, without recalling it: a stop by the switch the
// player moves for it, a coupler or tremulant by its own switch.
juce::var ControlModel::holds(const std::vector<PlayerCombinations::Change>& changes) const {
  juce::Array<juce::var> out;
  for (const auto& c : changes) {
    if (!c.engage) continue;
    Id sid = c.id;
    if (c.kind == PlayerCombinations::ElementKind::Stop) {
      sid = proc_.stopKnobFor(c.id);
      if (sid == 0) continue;
    }
    if (const auto at = switchIndex_.find(static_cast<int64_t>(sid)); at != switchIndex_.end()) out.add(at->second);
  }
  return out;
}

bool ControlModel::consoleObject(Type type, int index) const {
  if (type == Type::Switch) return switches_[static_cast<size_t>(index)].console;
  if (type == Type::Control) return controls_[static_cast<size_t>(index)].console;
  if (type == Type::Organ) return !proc_.favourites().organs.at(index + 1).empty();
  return true;
}

juce::var ControlModel::list(Type type, Error& error, bool all) {
  if (!ensureFor(type, error)) return {};
  if (type == Type::Program) return program();
  auto* o = new juce::DynamicObject();
  juce::var v(o);
  o->setProperty("session", session());
  o->setProperty("type", juce::String(std::string(typeInfo(type)->name)));
  juce::Array<juce::var> items;
  const int n = count(type);
  for (int i = 0; i < n; ++i)
    if (all || consoleObject(type, i)) items.add(object(type, i));
  // `count` is every object, so indices run 0 to count - 1 whatever is listed.
  o->setProperty("count", n);
  o->setProperty("listed", items.size());
  o->setProperty("items", items);
  return v;
}

juce::var ControlModel::describe(Type type, int index, Error& error) {
  if (!ensureFor(type, error)) return {};
  if (index < 0 || index >= count(type)) {
    error = Error::OutOfRange;
    return {};
  }
  return object(type, index);
}

bool ControlModel::get(Type type, int index, int& value, Error& error) {
  if (!ensureFor(type, error)) return false;
  const TypeInfo* info = typeInfo(type);
  if (info == nullptr || (type != Type::Program && !info->hasValue)) {
    error = Error::UnknownType;
    return false;
  }
  if (index < 0 || index >= count(type)) {
    error = Error::OutOfRange;
    return false;
  }
  value = valueOf(type, index);
  return true;
}

juce::var ControlModel::dump(Type type, Error& error) {
  if (!ensureFor(type, error)) return {};
  const TypeInfo* info = typeInfo(type);
  if (info == nullptr || !info->hasValue) {
    error = Error::UnknownType;
    return {};
  }
  auto* o = new juce::DynamicObject();
  juce::var v(o);
  juce::Array<juce::var> values;
  const int n = count(type);
  for (int i = 0; i < n; ++i) values.add(valueOf(type, i));
  o->setProperty("session", session());
  o->setProperty("type", juce::String(std::string(info->name)));
  o->setProperty("first", 0);
  o->setProperty("count", n);
  o->setProperty("values", values);
  return v;
}

// What the settings lock covers in the program's own windows.
static bool isSetting(Type type) {
  return type == Type::Rank || type == Type::Pipe || type == Type::Brightness || type == Type::Bass ||
         type == Type::Pan || type == Type::Width || type == Type::Route;
}
static bool isSetting(ProgramProp prop) {
  return prop == ProgramProp::EqOn || prop == ProgramProp::Polyphony || prop == ProgramProp::RealtimeThreads ||
         prop == ProgramProp::RoomOn || prop == ProgramProp::RoomWet || prop == ProgramProp::SparseLoading ||
         prop == ProgramProp::AttackDb || prop == ProgramProp::AttackMs;
}

Error ControlModel::set(Type type, int index, int& value) {
  Error e;
  if (!ensure(e)) return e;
  if (type == Type::Program) {
    e = setProgram(static_cast<ProgramProp>(index), value);
    if (e == Error::None) value = programValue(static_cast<ProgramProp>(index));
    return e;
  }
  const TypeInfo* info = typeInfo(type);
  if (info == nullptr) return Error::UnknownType;
  if (index < 0 || index >= count(type)) return Error::OutOfRange;
  if (info->access == Access::Press) {
    // A press-type object takes 1 as a press and 0 as nothing.
    if (value == 1) e = press(type, index);
    value = valueOf(type, index);
    return e;
  }
  if (info->access != Access::Set) return Error::ReadOnly;
  if (isSetting(type) && proc_.settingsLock().closed()) return Error::NotAllowed;
  if (type == Type::Switch) {
    const auto id = static_cast<Id>(switches_[static_cast<size_t>(index)].id);
    if (value == 2) value = proc_.shownSwitchEngaged(id) ? 0 : 1;
    if (value < 0 || value > 1) return Error::BadValue;
    proc_.setSwitchEngaged(id, value == 1);
  } else if (type == Type::Control) {
    if (value < info->min || value > info->max) return Error::BadValue;
    proc_.setControlValue(static_cast<Id>(controls_[static_cast<size_t>(index)].id), value);
  } else if (type == Type::Rank) {
    if (value < info->min || value > info->max) return Error::BadValue;
    // As the Voicing tab does: heard at once, on the notes sounding too.
    const auto id = static_cast<Id>(ranks_[static_cast<size_t>(index)].id);
    PipeVoicing pv = proc_.voicing().live().rank(id);
    pv.gainDb = static_cast<float>(value) / 10.0f;
    proc_.editVoicing([&](VoicingAB& v) { v.live().setRank(id, pv); });
    proc_.voicingChanged();
  } else if (type == Type::Pipe) {
    if (value < info->min || value > info->max) return Error::BadValue;
    const auto id = static_cast<Id>(pipes_[static_cast<size_t>(index)].id);
    PipeVoicing pv = proc_.voicing().live().pipe(id);
    pv.gainDb = static_cast<float>(value) / 10.0f;
    proc_.editVoicing([&](VoicingAB& v) { v.live().setPipe(id, pv); });
    proc_.voicingChanged();
  } else if (type == Type::Brightness || type == Type::Bass) {
    // As the Voicing tab does: heard at once.
    if (value < info->min || value > info->max) return Error::BadValue;
    PipeVoicing pv = eqVoicing(index);
    (type == Type::Brightness ? pv.brightnessDb : pv.bassDb) = static_cast<float>(value) / 10.0f;
    setEqVoicing(index, pv);
    proc_.applyVoicingEq();
  } else if (type == Type::Pan || type == Type::Width) {
    if (value < info->min || value > info->max) return Error::BadValue;
    PipeVoicing pv = eqVoicing(index);
    (type == Type::Pan ? pv.balance : pv.width) = static_cast<float>(value) / 100.0f;
    setEqVoicing(index, pv);
    proc_.applyVoicingEq();
  } else if (type == Type::Division || type == Type::Pair || type == Type::Ranklevel) {
    // The live levels: heard at once.
    if (value < info->min || value > info->max) return Error::BadValue;
    if (type == Type::Division)
      proc_.setLiveDivisionLevel(
          proc_.liveDivisionIndexOf(static_cast<Id>(divisions_[static_cast<size_t>(index)].id)), value);
    else if (type == Type::Pair)
      proc_.setLivePairLevel(index, value);
    else
      proc_.setLiveRankLevel(proc_.liveRankIndexOf(static_cast<Id>(ranks_[static_cast<size_t>(index)].id)),
                             value);
  } else if (type == Type::Mute || type == Type::Solo) {
    // As the Mixer tab's buttons: heard at once, the faders untouched.
    const StripRef s = stripAt(index);
    const auto strip = static_cast<LiveLevels::Strip>(s.strip);
    const bool now = type == Type::Mute ? proc_.liveMuted(strip, s.index) : proc_.liveSoloed(strip, s.index);
    if (value == 2) value = now ? 0 : 1;
    if (value < 0 || value > 1) return Error::BadValue;
    if (type == Type::Mute) proc_.setLiveMuted(strip, s.index, value == 1);
    else proc_.setLiveSoloed(strip, s.index, value == 1);
  } else if (type == Type::Route) {
    // As Rank routing does: the rank's main perspective to that output or
    // speaker group, heard from the next note. Its other perspectives stay
    // where they were. Through the processor, which holds the audio thread
    // off the routes while they change and places the rank in its group.
    const int outputs = proc_.mixBusCount();
    const auto& groups = proc_.mixer().groups;
    if (value < 1 || value > outputs + static_cast<int>(groups.size())) return Error::BadValue;
    const auto id = static_cast<Id>(ranks_[static_cast<size_t>(index)].id);
    const std::variant<BusId, int> dest =
        value <= outputs ? std::variant<BusId, int>(proc_.mixBusAt(value - 1))
                         : std::variant<BusId, int>(groups[static_cast<size_t>(value - outputs - 1)].groupId);
    proc_.setRankRoutes({{id, dest}});
    proc_.markSettingsDirty();
  } else if (type == Type::Tremulant) {
    if (value < 0 || value > 1) return Error::BadValue;
    const auto sw = tremulants_[static_cast<size_t>(index)].switchId;
    if (sw == 0) return Error::ReadOnly;
    proc_.setSwitchEngaged(static_cast<Id>(sw), value == 1);
  } else if (type == Type::Note) {
    if (value < 0 || value > 1) return Error::BadValue;
    // As a key drawn on the console: on a channel that plays this keyboard for
    // a message with no console, or on the keyboard itself where none does (two
    // consoles on one channel, a pedal without one). Let go where it went down.
    const auto keyboard = static_cast<Id>(keyboards_[static_cast<size_t>(index / 128)].id);
    const int note = index % 128;
    int channel = proc_.clickChannelForKeyboard(keyboard);
    if (const auto sent = keysSent_.find(index); sent != keysSent_.end()) {
      channel = sent->second;
      keysSent_.erase(sent);
    }
    if (value == 1) keysSent_[index] = channel;
    if (channel < 1)
      proc_.pressKeyDirect(keyboard, note, value == 1);
    else if (value == 1)
      proc_.keyboardState().noteOn(channel, note, 0.8f);
    else
      proc_.keyboardState().noteOff(channel, note, 0.0f);
    return Error::None;  // the key is down from the next audio block
  }
  value = valueOf(type, index);
  return Error::None;
}

Error ControlModel::press(Type type, int index) {
  Error e;
  if (!ensure(e)) return e;
  if (index < 0 || index >= count(type)) return Error::OutOfRange;
  switch (type) {
    case Type::General:
      proc_.pressGeneral(index + 1);
      return Error::None;
    case Type::Divisional: {
      const auto& d = divisionals_[static_cast<size_t>(index)];
      proc_.pressDivisional(static_cast<Id>(d.id), d.division);
      return Error::None;
    }
    case Type::Eqpreset:
      proc_.recallVoicingEqPreset(proc_.voicingEqPresets().all()[static_cast<size_t>(index)].id);
      return Error::None;
    case Type::Temperament:
      proc_.setTemperament(temperaments_[static_cast<size_t>(index)]);
      return Error::None;
    case Type::Switch: {
      // A drawstop toggled, or a momentary switch pressed and let go at once,
      // as the console's buttons do: a piston left engaged would hold its
      // noise pallet open (#776).
      const auto id = static_cast<Id>(switches_[static_cast<size_t>(index)].id);
      if (switches_[static_cast<size_t>(index)].latching) {
        proc_.setSwitchEngaged(id, !proc_.shownSwitchEngaged(id));
      } else {
        proc_.setSwitchEngaged(id, true);
        proc_.setSwitchEngaged(id, false);
      }
      return Error::None;
    }
    case Type::Command:
      switch (static_cast<Command>(index)) {
        case Command::Panic: proc_.releaseAllKeys(); break;
        case Command::GeneralCancel: proc_.pressGeneralCancel(); break;
        case Command::StepperNext: proc_.stepperNext(); break;
        case Command::StepperPrevious: proc_.stepperPrev(); break;
        case Command::StepperFirst: proc_.stepperFirst(); break;
        case Command::StepperLast: proc_.stepperLast(); break;
        case Command::EqPresetNext: proc_.stepVoicingEqPreset(1); break;
        case Command::EqPresetPrevious: proc_.stepVoicingEqPreset(-1); break;
        case Command::Quit: return quitOrPowerOff(false);
        case Command::PowerOff: return quitOrPowerOff(true);
        case Command::ScorePageForward: proc_.turnScorePage(true); break;
        case Command::ScorePageBack: proc_.turnScorePage(false); break;
      }
      return Error::None;
    case Type::Organ: {
      // As the Open window: a set on a drive not plugged in opens its kept copy.
      const juce::File f = organFile(index);
      if (f == juce::File() || (!f.existsAsFile() && !MasterpieceProcessor::portableCopyFor(f).existsAsFile()))
        return Error::NoOrgan;
      if (!proc_.onLoadOrganRequest) return Error::NotAllowed;
      proc_.onLoadOrganRequest(f);
      return Error::None;
    }
    default:
      return Error::ReadOnly;
  }
}

Error ControlModel::learn(Type type, int index) {
  Error e;
  if (!ensure(e)) return e;
  if (index < 0 || index >= count(type)) return Error::OutOfRange;
  if (proc_.settingsLock().closed()) return Error::NotAllowed;
  switch (type) {
    case Type::Switch: {
      const auto& s = switches_[static_cast<size_t>(index)];
      proc_.beginLearnAs(MidiTargetKind::Switch, static_cast<Id>(s.id),
                         s.latching ? MidiTrigger::Toggle : MidiTrigger::Momentary);
      return Error::None;
    }
    case Type::Tremulant: {
      const auto sw = tremulants_[static_cast<size_t>(index)].switchId;
      if (sw == 0) return Error::ReadOnly;
      proc_.beginLearnAs(MidiTargetKind::Switch, static_cast<Id>(sw), MidiTrigger::Toggle);
      return Error::None;
    }
    case Type::General:
      proc_.beginLearnAs(MidiTargetKind::PlayerGeneral, static_cast<Id>(index + 1), MidiTrigger::Momentary);
      return Error::None;
    case Type::Divisional: {
      const auto& d = divisionals_[static_cast<size_t>(index)];
      proc_.beginLearnAs(MidiTargetKind::PlayerDivisional, playerDivisionalTarget(static_cast<Id>(d.id), d.division),
                         MidiTrigger::Momentary);
      return Error::None;
    }
    default:
      return Error::ReadOnly;
  }
}

Error ControlModel::cancelLearn() {
  proc_.cancelLearn();
  return Error::None;
}

// Off unless the player allowed it, and never in the first two minutes: a
// noisy input learned for this would otherwise shut a console down at every
// power-on, before anyone could reach it.
Error ControlModel::quitOrPowerOff(bool powerOff) {
  if (!proc_.remoteSettings().allowPowerOff || !proc_.onPowerRequest) return Error::NotAllowed;
  if (juce::Time::getMillisecondCounter() - startedMs_ < 120000) return Error::Busy;
  // After this request has been answered.
  auto request = proc_.onPowerRequest;
  juce::Timer::callAfterDelay(300, [request, powerOff] { request(powerOff); });
  return Error::None;
}

Error ControlModel::setProgram(ProgramProp prop, int value) {
  const int i = static_cast<int>(prop);
  if (i < 0 || i >= kProgramCount) return Error::OutOfRange;
  const ProgramPropInfo& info = kProgram[i];
  if (!info.writable) return Error::ReadOnly;
  if (value < info.min || value > info.max) return Error::BadValue;
  const auto& lock = proc_.settingsLock();
  if (isSetting(prop) && lock.closed()) return Error::NotAllowed;
  if (prop == ProgramProp::Setter && value == 1 && lock.combinationsClosed()) return Error::NotAllowed;
  switch (prop) {
    case ProgramProp::MasterGain: {
      const float db = static_cast<float>(value) / 10.0f;
      const float g = db <= -40.0f ? 0.0f : juce::Decibels::decibelsToGain(db);
      if (auto* p = proc_.apvts().getParameter("masterGain")) p->setValueNotifyingHost(p->convertTo0to1(g));
      proc_.markMasterGainDirty();
      break;
    }
    case ProgramProp::Transpose: proc_.setTranspose(value); break;
    case ProgramProp::Temperament:
      if (value >= static_cast<int>(temperaments_.size())) return Error::BadValue;
      proc_.setTemperament(temperaments_[static_cast<size_t>(value)]);
      break;
    case ProgramProp::StepperFrame: proc_.stepperGoto(value + 1); break;
    case ProgramProp::Setter: proc_.setCaptureMode(value == 1); break;
    case ProgramProp::EqOn: {
      auto eq = proc_.voicingEq();
      eq.on = value == 1;
      proc_.setVoicingEq(eq);
      break;
    }
    case ProgramProp::EqPreset: {
      const auto all = proc_.voicingEqPresets().all();
      if (value < 0 || value >= static_cast<int>(all.size())) return Error::BadValue;
      proc_.recallVoicingEqPreset(all[static_cast<size_t>(value)].id);
      break;
    }
    case ProgramProp::Polyphony: proc_.setPolyphonyLimit(value); break;
    case ProgramProp::RealtimeThreads: proc_.setRealtimeThreads(value == 1); break;
    // The recorders from a remote (#1081): no file dialog, a dated file.
    case ProgramProp::MidiRecorder:
      if ((value == 1) != proc_.recorder().isRecording())
        proc_.pressRecorderButton(true, MasterpieceProcessor::recordingsFolder());
      break;
    case ProgramProp::AudioRecorder:
      if (value == 0) proc_.audioRecorder().stop();
      else if (proc_.startAudioRecording() == juce::File()) return Error::Busy;
      break;
    case ProgramProp::Metronome: proc_.metronome().setEnabled(value == 1); break;
    case ProgramProp::MetronomeTempo:
      proc_.metronome().setTempo(value);
      proc_.noteMetronomeChanged();
      break;
    // Kept with the organ, as the Reverb page's are.
    case ProgramProp::RoomOn:
      proc_.convolver().setEnabled(value == 1);
      proc_.markSettingsDirty();
      break;
    case ProgramProp::RoomWet:
      proc_.convolver().setMix(static_cast<float>(value) / 100.0f);
      proc_.markSettingsDirty();
      break;
    case ProgramProp::PipeDetune: proc_.setPipeDetuneCents(static_cast<float>(value) / 10.0f); break;
    case ProgramProp::WindSway: proc_.setWindSwayCents(static_cast<float>(value) / 10.0f); break;
    case ProgramProp::PipeDrift: proc_.setPipeDriftCents(static_cast<float>(value) / 10.0f); break;
    case ProgramProp::SparseLoading: proc_.setSparseEvery(value); break;
    case ProgramProp::PedalCombinationsCoupled: proc_.setPedalCombinationsCoupled(value == 1); break;
    case ProgramProp::AttackDb: proc_.setAttack(static_cast<float>(value) / 10.0f, proc_.attackMs()); break;
    case ProgramProp::AttackMs: proc_.setAttack(proc_.attackDb(), value); break;
    default: return Error::ReadOnly;
  }
  return Error::None;
}

juce::var ControlModel::program() {
  auto* o = new juce::DynamicObject();
  juce::var v(o);
  for (const auto& p : kProgram) {
    // While loading, only what does not read the model.
    if (proc_.organLoading() && (p.prop == ProgramProp::Temperament || p.prop == ProgramProp::EqPreset)) continue;
    o->setProperty(juce::Identifier(juce::String(std::string(p.name))), programValue(p.prop));
  }
  return v;
}

PipeVoicing ControlModel::eqVoicing(int index) {
  const auto& v = proc_.voicing().live();
  if (index < static_cast<int>(ranks_.size())) return v.rank(static_cast<Id>(ranks_[static_cast<size_t>(index)].id));
  return v.division(static_cast<Id>(divisions_[static_cast<size_t>(index) - ranks_.size()].id));
}

void ControlModel::setEqVoicing(int index, const PipeVoicing& pv) {
  proc_.editVoicing([&](VoicingAB& v) {
    if (index < static_cast<int>(ranks_.size()))
      v.live().setRank(static_cast<Id>(ranks_[static_cast<size_t>(index)].id), pv);
    else
      v.live().setDivision(static_cast<Id>(divisions_[static_cast<size_t>(index) - ranks_.size()].id), pv);
  });
}

int ControlModel::stripCount() {
  return static_cast<int>(ranks_.size() + divisions_.size()) + proc_.liveGroupCount() +
         juce::jmin(proc_.mixBusCount(), LiveLevels::kMaxPairs);
}

ControlModel::StripRef ControlModel::stripAt(int index) {
  const int ranks = static_cast<int>(ranks_.size());
  const int divisions = static_cast<int>(divisions_.size());
  const int groups = proc_.liveGroupCount();
  if (index < ranks)
    return {static_cast<int>(LiveLevels::Strip::Rank),
            proc_.liveRankIndexOf(static_cast<Id>(ranks_[static_cast<size_t>(index)].id))};
  index -= ranks;
  if (index < divisions)
    return {static_cast<int>(LiveLevels::Strip::Division),
            proc_.liveDivisionIndexOf(static_cast<Id>(divisions_[static_cast<size_t>(index)].id))};
  index -= divisions;
  if (index < groups) return {static_cast<int>(LiveLevels::Strip::Group), index};
  return {static_cast<int>(LiveLevels::Strip::Pair), index - groups};
}

juce::var ControlModel::identity() {
  auto* o = new juce::DynamicObject();
  juce::var v(o);
  o->setProperty("protocol", juce::String(std::string(kProtocolName)));
  o->setProperty("version", juce::String(kMajor) + "." + juce::String(kMinor));
  o->setProperty("program", "Masterpiece");
  o->setProperty("programVersion", juce::String(MP_VERSION));
  o->setProperty("session", session());
  o->setProperty("organ", proc_.loadedOrganFile() == juce::File() ? juce::var()
                                                                  : juce::var(proc_.organModel().organName.empty()
                                                                                  ? proc_.loadedOrganFile().getFileNameWithoutExtension()
                                                                                  : text(proc_.organModel().organName)));
  juce::Array<juce::var> types;
  for (const auto& t : kTypes) types.add(juce::String(std::string(t.plural)));
  o->setProperty("types", types);
  return v;
}

void ControlModel::poll(std::vector<Change>& out, bool readings) {
  // The program's own properties, loading or not.
  if (seenProgram_.size() != static_cast<size_t>(kProgramCount)) seenProgram_.assign(kProgramCount, INT32_MIN);
  for (int i = 0; i < kProgramCount; ++i) {
    const auto prop = static_cast<ProgramProp>(i);
    if (proc_.organLoading() && (prop == ProgramProp::Temperament || prop == ProgramProp::EqPreset)) continue;
    const bool reading = prop == ProgramProp::SoundingVoices || prop == ProgramProp::LoadProgress ||
                         prop == ProgramProp::LateBlocks;
    if (reading && !readings) continue;
    const int v = programValue(prop);
    if (v != seenProgram_[static_cast<size_t>(i)]) {
      seenProgram_[static_cast<size_t>(i)] = v;
      out.push_back({Type::Program, i, v});
    }
  }
  Error e;
  if (!ensure(e)) return;
  if (polledFor_ != builtFor_) {
    // A new organ: the lists are new; clients dump again.
    polledFor_ = builtFor_;
    seen_.assign(kTypeCount, {});
    for (const auto& t : kTypes) {
      if (!t.hasValue || t.type == Type::Program) continue;
      auto& s = seen_[static_cast<size_t>(t.type)];
      const int n = count(t.type);
      s.resize(static_cast<size_t>(n));
      for (int i = 0; i < n; ++i) s[static_cast<size_t>(i)] = valueOf(t.type, i);
    }
    return;
  }
  for (const auto& t : kTypes) {
    if (!t.hasValue || t.type == Type::Program) continue;
    // Wind pressure moves with every note: a reading, sent twice a second (#571).
    if (t.type == Type::Windchest && !readings) continue;
    auto& s = seen_[static_cast<size_t>(t.type)];
    const int n = count(t.type);
    if (static_cast<int>(s.size()) != n) s.assign(static_cast<size_t>(n), INT32_MIN);  // presets added or removed
    for (int i = 0; i < n; ++i) {
      const int v = valueOf(t.type, i);
      if (v != s[static_cast<size_t>(i)]) {
        s[static_cast<size_t>(i)] = v;
        out.push_back({t.type, i, v});
      }
    }
  }
}

}  // namespace mp::api
