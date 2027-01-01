// Control graph: couplers/key actions + combinations/stepper/crescendo.
// MIDI event expansion happens pre-voice: note -> list of (division, midiNote, velScale)
// honouring condition switches, melody/bass pick, increment/shift, pizz/reit modes.
// Combinations drive switch states; audio only sees switch->rank-enable + continuous values.
#pragma once
#include "../mp_core/OdfLoader.h"
#include "../mp_core/OrganModel.h"
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <utility>
#include <vector>

namespace mp {

// One division a key press reaches.
//
// `couplerSwitch` names the coupler that carried the note there, and is zero
// for the division the keyboard plays on its own. A coupler to a keyboard
// carries its switch on to the division that keyboard plays (#565). The two need different
// pipes: the keyboard's own division is opened by the organ's own wiring, the
// key's switch moving the pallet, while a coupled division has no key of its
// own pressed and the engine has to open its pipe itself.
struct ExpandedNote {
  int divisionId = 0;
  int midiNote = 60;
  float velScale = 1.0f;
  Id couplerSwitch = 0;
};

// One sounding pipe for a key press: stop -> StopRank mapping window ->
// rank pipe by MIDI note (unification falls out: several division notes
// may resolve to the same pipe when the rank is short).
struct ResolvedPipe {
  Id stopId = 0;
  Id rankId = 0;
  Id pipeId = 0;
  int pipeMidiNote = 60;
  // The pipe itself, in the model the resolver was given: the caller need
  // not look for it by id in its rank a second time.
  const Pipe* pipe = nullptr;
};

// M1.3 key-on path (no audio): division + key + engaged stop set -> pipes.
// A stop sounds when its stopId is engaged AND it belongs to the division.
// Each StopRankEntry maps [first, first+num) division notes to rank notes
// via midiIncrement; missing rank pipe note = silent (no fallback).
// With `engagedSwitches`, a stop rank whose alternate-rank switch is engaged
// resolves to its alternate rank instead.
std::vector<ResolvedPipe> resolvePipes(const OrganModel& model, int divisionId,
                                       int midiNote,
                                       const std::unordered_set<Id>& engagedStops,
                                       const std::unordered_set<Id>* engagedSwitches = nullptr);
// The same, appended to `out`: for the audio thread, which keeps one list and
// its capacity from note to note and must not allocate.
void resolvePipesInto(const OrganModel& model, int divisionId, int midiNote,
                      const std::unordered_set<Id>& engagedStops,
                      const std::unordered_set<Id>* engagedSwitches,
                      std::vector<ResolvedPipe>& out);
// Both leave out the action noise rows (StopRankEntry::isActionNoise): those
// sound once as a key or a stop moves, never held with the key (#998).

// The key noise rows of the engaged stops that `effect` names
// (StopRankEntry::kOnEngage for a key going down, kOnDisengage for one coming
// up), appended to `out`: the pipe each sounds once for this division note.
void resolveKeyNoisesInto(const OrganModel& model, int divisionId, int midiNote, int effect,
                          const std::unordered_set<Id>& engagedStops,
                          std::vector<ResolvedPipe>& out);

// Key flow: which divisions a key press actually reaches, and at what pitch.
//
// A Hauptwerk organ has no coupler objects. It has KeyAction edges from a
// keyboard to another keyboard or to a division, each optionally gated on a
// switch. A manual's own keys reach its division through an ungated edge; a
// coupler is the same edge gated on a drawstop. So coupling is a graph walk,
// not a matrix, and "Great to Pedal 8" is one row that happens to be gated.
//
// The walk is breadth-first from the source keyboard, carrying the accumulated
// transposition, and terminates at divisions. Keyboards chain (input keyboard
// -> organ keyboard -> division is the ordinary shape) and a badly authored
// file can loop, so the walk is depth-bounded and remembers where it has been.
//
// It runs on the audio thread, on every note-on, so it allocates nothing: the
// caller owns the scratch and it keeps its capacity between notes.
struct KeyFlowScratch {
  std::vector<std::pair<Id, int>> frontier, next, seen;
  std::vector<std::pair<int, int>> emitted;
  // Beside frontier and next, one for one: the coupler switch that carried the
  // walk to that keyboard, zero for the keyboard played and its plain feeds.
  std::vector<Id> frontierGate, nextGate;

  // Called once, off the audio thread. The sizes are generous for an organ:
  // five manuals plus pedal, four or five hops of coupling.
  void reserve(size_t n = 64) {
    frontier.reserve(n);
    next.reserve(n);
    seen.reserve(n);
    emitted.reserve(n);
    frontierGate.reserve(n);
    nextGate.reserve(n);
  }
  void clear() {
    frontier.clear();
    next.clear();
    seen.clear();
    emitted.clear();
    frontierGate.clear();
    nextGate.clear();
  }
};

class CouplerMatrix {
public:
  void reset(const OrganModel& model);

  // Every division this key press reaches, from the keyboard it was played on,
  // given which switches are currently engaged. Appends to `out`.
  //
  // A keyboard the organ's key flow never explains — because its manuals are
  // wired to their pipework through the switch graph, which this does not walk
  // yet — gets every division at unison. That is what this did before the
  // graph existed, and an organ that plays too much is a far smaller fault
  // than one that plays nothing.
  //
  // The fallback is decided at load, from what the keyboard reaches with
  // NOTHING engaged and with every coupler engaged, never per note. Deciding it per note would make a unison
  // off — an edge that is live only while its switch is out — silence a
  // manual and then immediately un-silence it by falling back.
  //
  // `extreme` says where the key stands among the keys held on its keyboard:
  // kLowestHeld, kHighestHeld, both for a key held alone, neither for one in
  // the middle of a chord. A bass coupler carries only the lowest key and a
  // melody coupler only the highest; left at 0, neither carries anything.
  static constexpr int kLowestHeld = 1, kHighestHeld = 2;
  // Which extremes a held key is (#1242): the lowest held carries a bass
  // coupler only at or below `bassTop` (0: the whole keyboard), so a
  // melody played above it has no pedal; the highest held, a melody one.
  static int extremeOf(int midiNote, int lowest, int highest, int bassTop) {
    return (midiNote <= lowest && (bassTop <= 0 || midiNote <= bassTop) ? kLowestHeld : 0) |
           (midiNote >= highest ? kHighestHeld : 0);
  }
  void expandInto(int sourceKeyboardId, int midiNote, float velocity,
                  const std::unordered_set<Id>& engagedSwitches,
                  KeyFlowScratch& scratch, std::vector<ExpandedNote>& out,
                  int extreme = 0) const;
  // Whether the organ has a bass or a melody coupler at all, so a player
  // without one pays nothing for them.
  bool hasExtremeActions() const { return hasExtremeActions_ || hasProgramExtremes_; }

  // Same, allocating its own scratch and result. For tests and tools, never
  // for the audio thread.
  std::vector<ExpandedNote> expand(
      int sourceKeyboardId, int midiNote, float velocity,
      const std::unordered_set<Id>& engagedSwitches) const;

  // Keyboards a player can play ON: those that drive the key-flow graph but
  // are never driven by it. Everything downstream is the organ's own internal
  // wiring. Sorted by keyboard id, so the order is stable across loads.
  const std::vector<Id>& inputKeyboards() const { return inputKeyboards_; }
  // The division a keyboard is really for, used to name it and to order the
  // manuals. 0 when the graph does not reach one.
  Id primaryDivisionFor(Id keyboardId) const;
  // Hauptwerk's default MIDI assignment code for a playable keyboard (1 =
  // pedal, 2 = first manual, ...). The drawn keyboards a player touches do not
  // carry it; the organ's internal keyboards they feed do, so this follows the
  // ungated key flow until it finds one. 0 when nothing declares it.
  int assignmentCodeFor(Id keyboardId) const;
  // The keyboard a player plays that this one stands for. A console draws
  // its manuals as keyboards of their own, joined to the playable ones by
  // plain unison key flow, and it is the playable one the player assigns to
  // a MIDI channel. A playable keyboard is its own; 0 when none is joined.
  Id inputKeyboardFor(Id keyboardId) const;
  // The keyboard whose MIDI plays this one. A playable keyboard that moves a
  // drawn one plays all the drawn one does and carries the couplers; the drawn
  // one may reach no pipes at all. So its MIDI is the playable one's. Any
  // other keyboard, a drawn one that plays the playable included, is its own.
  Id midiKeyboardFor(Id keyboardId) const {
    return movedByInput_.count(keyboardId) != 0 ? inputKeyboardFor(keyboardId) : keyboardId;
  }
  // A display name for a playable keyboard, taken from the division it
  // reaches rather than from its own name, which is a layout label
  // ("CustPg1_InputKbd_DivCode2") and no use to a player.
  std::string keyboardName(Id keyboardId) const;

  // True when the organ declared no usable key flow and expand() is therefore
  // sounding every division. Worth surfacing: it means couplers do nothing.
  bool usingFallback() const { return edges_.empty(); }

  // A program coupler: the player draws it, and a key on the destination's
  // keyboard sounds the source's division at the key's note plus the shift.
  // The program couplers do not chain: they are not part of the organ's own
  // key flow, and a real console's couplers do not chain either.
  struct ProgramCoupler {
    Id switchId = 0;
    Id destDivision = 0;
    Id srcDivision = 0;
    int shift = 0;  // -12 for 16', 0 for 8', +12 for 4'
    // 0 for every key; kLowestHeld for a bass coupler, kHighestHeld for a
    // melody coupler: only the lowest or the highest key held carries it.
    int extreme = 0;
  };
  // The program couplers, built at load. With none, walk() does no extra
  // work at all beyond the check.
  void setProgramCouplers(std::vector<ProgramCoupler> couplers);

  // Keyboards whose own division the organ reaches through its switches, key
  // switch to division input (#345). A key played on one does not sound that
  // division itself: the input does, while the wiring lets it through, which
  // is what makes a unison off work. Couplers off the keyboard still walk.
  // Set after reset(), so the fallback decided there is not affected.
  void setSwitchFedKeyboards(std::unordered_set<Id> keyboards) { switchFed_ = std::move(keyboards); }

  // The divisions a coupler to this keyboard reaches: the keyboard's own, and
  // those its ungated key flow carries on to. The walk names the coupler for
  // each of them (#565). For the load, never for the audio thread.
  std::vector<Id> divisionsThrough(Id keyboardId) const;

private:
  bool conditionMet(const KeyAction& a,
                    const std::unordered_set<Id>& engaged) const;
  // The walk itself, with no fallback. Used to decide which keyboards need one.
  void walk(int sourceKeyboardId, int midiNote, float velocity,
            const std::unordered_set<Id>& engagedSwitches,
            KeyFlowScratch& scratch, std::vector<ExpandedNote>& out,
            int extreme = 0) const;
  bool hasExtremeActions_ = false;

  const OrganModel* model_ = nullptr;
  // Key-flow edges indexed by source keyboard, so a note-on never scans the
  // whole table: a large organ declares thousands of them.
  std::unordered_map<Id, std::vector<const KeyAction*>> edges_;
  std::vector<Id> inputKeyboards_;
  std::unordered_map<Id, Id> primaryDivision_;
  std::unordered_map<Id, int> assignmentCode_;
  std::unordered_map<Id, Id> inputFor_;
  std::unordered_set<Id> movedByInput_;  // those of inputFor_ a playable keyboard moves
  // The division each keyboard sounds. Usually the organ's own hint; for the
  // internal coupling keyboards, inherited from whatever feeds them.
  std::unordered_map<Id, Id> divisionOfKeyboard_;
  // Divisions a keyboard reaches at unison through a row behind a switch: a
  // unison off. That row decides, so no keyboard's hint adds them to the walk.
  std::unordered_set<Id> rowGatedDivisions_;
  // Keyboards whose key flow reaches no division at all, and which therefore
  // sound every division rather than nothing.
  std::unordered_set<Id> needsFallback_;
  std::unordered_set<Id> switchFed_;
  // The program couplers by their destination division.
  std::unordered_map<Id, std::vector<ProgramCoupler>> programByDest_;
  bool hasProgramCouplers_ = false;
  bool hasProgramExtremes_ = false;  // a program bass or melody coupler among them
};

// Which keyboard the on-screen fallback piano (and an unmapped MIDI channel)
// should play when nobody has chosen one.
//
// When the organ declares a compass, this is the widest one — a manual, never
// the pedalboard. Plenty of sets declare none at all (Nancy leaves
// KeyGen_NumberOfKeys empty on every keyboard), and the widest-of-nothing
// tie-break lands on the pedal, so the piano plays the one division the
// player almost certainly did not draw stops for. In that case it is the
// manual whose division ships the most playable pipework, preferring a manual
// over the pedal and an unenclosed division over an enclosed one — a shut
// swell shoe must never be able to silence the default.
Id defaultKeyboard(const OrganModel& model, const CouplerMatrix& flow);

// True when the organ draws at least one manual key-by-key from a KeyImageSet.
// A set whose manuals are part of a photographed backdrop (Nancy) draws none,
// and then the fallback piano is the only thing playable with the mouse.
bool hasDrawnManuals(const OrganModel& model);

// M2.4 runtime: current position of every continuous control (swell shoes,
// crescendo wheels, generic assignable controls), plus the linkages that let
// one drive another.
//
// Values are held in the ODF's own 0..127 domain because that is what the file
// and MIDI both speak; consumers that need a normalised position ask for it.
// Linkages are resolved by repeated relaxation rather than a topological sort:
// the loader already rejects cycles (continuous-control-feedback-loop), so a
// bounded number of passes settles the graph, and a file that slipped a cycle
// past the validator degrades to a stale value instead of hanging the engine.
class ContinuousControlBank {
public:
  // The timed linkages into the controls in waitForTime act only in time:
  // a settle before setTimed(true) leaves those controls at their defaults,
  // and once timed they move from there as the organ has them move. The
  // Rotterdam Transept staggers its eleven bellows with a start-up ramp of
  // eleven seconds; settled at once, every inlet opened together, the
  // bellows ran in step and all of them were empty at the same moment
  // (#1121).
  void reset(const OrganModel& model, const std::unordered_set<Id>* waitForTime = nullptr);

  // Set a control from MIDI or the UI. Out-of-range input is clamped to the
  // control's declared range, never wrapped.
  void setValue(Id controlId, int value);
  // Set a control from a reading that falls between two steps, such as a wind
  // gauge. value() reports the nearest step, an exact half rounding down; the
  // linkages that read the control see the reading itself. Azzio's wind
  // gauge is 63.5 at rest and 65.5 at its 4 inch working pressure, and its
  // delay ramp is (gauge - 63.5) * 63.5: read in whole steps, 65.5 became 65
  // and the ramp stopped at 95 of 127 (#546).
  //
  // The graph is woken when the step changes, or when the reading has moved
  // by wakeStep since it last woke it. A gauge whose linkages open a wind
  // valve passes a wakeStep of 0: Rotterdam's non-return valves open on the
  // komurka gauge minus the trunk gauge times 10000, and a chain woken every
  // eighth of a step (a quarter inch of wind) left them shut (#1121).
  void setExact(Id controlId, double value, double wakeStep = 1.0 / 8.0);
  int value(Id controlId) const;
  // What a linkage reads from the control: the reading between two steps
  // when it holds one, the step otherwise. 0 for an unknown control.
  double readingOf(Id controlId) const;
  // Position within the control's own min..max, as 0..1. Returns 0 for an
  // unknown control. Honours the ODF's inverted flag, so a reversed shoe
  // reads 1.0 when it is open, like every other shoe.
  double normalised(Id controlId) const;

  // Carry controls along their linkages. Called after setValue()s, once per
  // control block — never per sample. A linkage whose source has not moved
  // since it last fired leaves a drawn or clickable destination alone; any
  // other is recomputed.
  //
  // `pinned` is the control the player just moved, and nothing may overwrite
  // it. Consoles wire a shoe and its internal twin to follow EACH OTHER, so
  // that either can be moved — Nancy's crescendo pedal and its "extension" are
  // such a pair. Without a pin the twin's old value wins on the very first
  // pass and the shoe snaps straight back to where it was, which looks exactly
  // like a crescendo that was never wired up.
  // `engagedSwitches` decides which linkages are live. A linkage that names a
  // ConditionSwitchID is NOT a permanent wire: it is what a preset Load or a
  // "reset to defaults" button is made of, and it must fire only while its
  // switch is engaged. Running them unconditionally holds every control the
  // organ offers a preset for at its stored value, so dragging one snaps
  // straight back and the panel looks broken rather than wrongly wired.
  //
  // Passing nothing means "no switch is engaged", which is the safe reading:
  // an unconditional wire still runs, a conditional one waits to be asked.
  void propagate(Id pinned = 0,
                 const std::unordered_set<Id>* engagedSwitches = nullptr);

  // Timed linkages (LinkTypeCode 2 and 3, #811). Until setTimed(true) every
  // linkage acts at once, as an organ settles while it loads; reset() puts the
  // bank back there. Once timed, a Willis or inertia linkage sets where its
  // destination is going, and advance() moves the destination toward it by the
  // time that has passed: call it once per control block, before propagate().
  void setTimed(bool on);
  bool timed() const { return timed_; }
  void advance(double seconds);
  // Whether a timed linkage is still on its way.
  bool moving() const { return !movingList_.empty(); }
  // How many propagates carried only the controls timed linkages moved.
  size_t movedPasses() const { return movedPasses_; }

  // Convenience for the audio graph: shutter position 0..1 for an enclosure,
  // via whichever continuous control drives it. An enclosure with no control
  // is fully open, which is the safe reading — a silent organ is worse than an
  // unexpressive one.
  double shutterFor(const Enclosure& e) const;

  size_t size() const { return vals_.size(); }

private:
  const OrganModel* model_ = nullptr;
  // Each control's slot, its value and range, in plain arrays.
  std::unordered_map<Id, int32_t> index_;
  std::vector<int> vals_, lo_, hi_;
  // Parallel to vals_: the reading between two steps that setExact() was
  // given, or NaN when the control holds a whole step.
  std::vector<double> exact_;
  // Parallel to vals_: the reading the graph was last woken for.
  std::vector<double> flagged_;
  // The linkages compiled against those slots at reset.
  struct Link {
    int32_t src = -1, dst = -1;
    Id dstId = 0;
    Id condition = 0;
    bool whenEngaged = true;
    // Into a drawn or clickable control, or between twins: fires only when
    // its source moves (see propagate).
    bool carriesChange = false;
    // Index into motions_ for a timed linkage, -1 for one that acts at once.
    int32_t motion = -1;
    // A timed linkage that does nothing until the bank is timed (reset()).
    bool waitsForTime = false;
    const ContinuousControlLinkage* link = nullptr;
  };
  // Where a timed linkage's destination is and is going.
  struct Motion {
    int32_t dst = -1;
    int type = 1;
    double tau = 0.0;          // Willis: seconds
    double accel = 0.0;        // inertia: per second squared, per step left
    double damping = 0.0;      // inertia: per second
    double pos = 0.0, vel = 0.0, target = 0.0;
    bool live = false;         // its condition met: it owns the destination
    bool listed = false;       // in movingList_
  };
  std::vector<Motion> motions_;
  std::vector<int32_t> movingList_;
  bool timed_ = false;
  bool anyWaitsForTime_ = false;
  void writeMotion(Motion& m, bool settled);
  struct DoubleLink {
    int32_t a = -1, b = -1, dst = -1;
    const ContinuousControlDoubleLinkage* link = nullptr;
  };
  std::vector<Link> links_;
  std::vector<DoubleLink> doubles_;
  // Per single linkage, the source value it last carried, or kNotLive before
  // the first one and while its condition is not met: it fires on a change.
  static constexpr int kNotLive = std::numeric_limits<int>::min();
  std::vector<int> linkSeen_;
  // Whether a value has changed since the last propagate, and the switches it
  // ran with: with neither changed, the settled graph is left as it is.
  bool dirty_ = true;
  std::unordered_set<Id> lastSwitches_;
  // Whether the last pass left the graph settled: a pass from moved controls
  // builds on that, and a graph still changing at the pass cap has none.
  bool settled_ = false;

  // Controls a timed linkage moved since the last propagate, with a flag per
  // control so each is listed once. From a settled graph these are all that
  // can change anything, and propagateMoved() carries only them (#811).
  std::vector<int32_t> moved_, frontier_;
  std::vector<char> movedFlag_;
  size_t movedPasses_ = 0;
  void markMoved(int32_t slot);
  void clearMoved();
  void propagateMoved(const std::unordered_set<Id>& switches);
  // Per control, the single linkages that read or write it, and the double
  // linkages that read or write it, each in the order the full pass runs them.
  std::vector<std::vector<int32_t>> singlesBySlot_, doublesBySlot_;
  // A pass's queues, smallest index first, and whether each linkage is queued.
  std::vector<int32_t> singleHeap_, doubleHeap_;
  std::vector<char> singleQueued_, doubleQueued_;

  // One linkage applied, as a pass applies it: true when its destination
  // changed.
  bool runSingle(size_t li, const std::unordered_set<Id>& switches, int pinnedSlot);
  bool runDouble(size_t di, int pinnedSlot);
  // What a linkage reads from a control: the reading between two steps when
  // setExact() gave one, the step otherwise.
  double reading(int i) const {
    return std::isnan(exact_[i]) ? static_cast<double>(vals_[i]) : exact_[i];
  }
  int clampSlot(int i, double scaled) const {
    const int v = static_cast<int>(scaled < 0.0 ? scaled - 0.5 : scaled + 0.5);
    return v < lo_[i] ? lo_[i] : (v > hi_[i] ? hi_[i] : v);
  }
  // A linkage's answer written to its destination: the nearest step, as
  // clampSlot() gives it, and when kept the answer itself between the steps.
  // True when either changed.
  bool writeLinked(int i, double scaled, bool keepExact);

  int clampToRange(const ContinuousControl& c, int v) const;
};

} // namespace mp
