// The organ's network: everything between a key or a drawstop and a pipe.
//
// The processor asks one object for the state of every switch and continuous
// control, moves them, and lets time pass. Two implementations stand behind
// this interface, chosen at load:
//
//   * LegacyNetwork: the SwitchNetwork and ContinuousControlBank the engine
//     has always used, with every special case the organs at hand needed.
//     The default, and unchanged.
//   * EventNetwork: Hauptwerk's object model taken literally, event-driven on
//     a clock of its own. Switched on by the "useEventNetwork" setting or the
//     MP_EVENT_NETWORK=1 environment variable, so both can be played and
//     traced side by side (see TraceSimulator).
//
// The switch and control calls mirror what the processor already asked of
// SwitchNetwork and ContinuousControlBank, so wrapping the old ones changes
// nothing. The key calls and the listener are what the trace simulator and
// the event network add: the processor still walks its own key paths.
#pragma once
#include "../mp_core/OrganModel.h"

#include <cstdint>
#include <memory>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mp {

// A pipe as the network names it.
struct NetworkPipe {
  const Pipe* pipe = nullptr;
  Id rank = 0, id = 0;
};

// What a network reports as it moves, with the time on its own clock in
// seconds. Every call is made from inside the network's own calls, on the
// thread that made them; an implementation must not allocate to make them.
class NetworkListener {
public:
  virtual ~NetworkListener() = default;
  virtual void switchMoved(Id /*switchId*/, bool /*engaged*/, double /*time*/) {}
  virtual void controlMoved(Id /*controlId*/, int /*value*/, double /*time*/) {}
  // A division's note is played (by key flow or a division input) or let go.
  virtual void divisionNote(Id /*divisionId*/, int /*midiNote*/, bool /*on*/, double /*time*/) {}
  // A pipe starts or stops speaking: through a drawn stop and a played
  // division note, or through its pallet switch.
  virtual void pipeMoved(Id /*rankId*/, Id /*pipeId*/, bool /*on*/, double /*time*/, const Pipe* /*pipe*/) {}
  // The pipes one instant moves, whole: all that stop, then all that start,
  // no pipe twice. `which` lists their places in `pipes`. One by one, in that
  // order, unless a listener takes the list.
  virtual void pipesMoved(const NetworkPipe* pipes, const int32_t* which, size_t count, bool on, double time) {
    for (size_t k = 0; k < count; ++k) {
      const NetworkPipe& p = pipes[static_cast<size_t>(which[k])];
      pipeMoved(p.rank, p.id, on, time, p.pipe);
    }
  }
};

// General rules on top of the literal object model: behaviour sample sets by
// well-known publishers rely on and Hauptwerk evidently has, written as rules
// for every organ, never keyed by an organ's id or name. Each can be switched
// off on its own for A/B (MP_NETWORK_RULES="-timedStart,+namedStartPair").
struct NetworkRules {
  // LoadSettle: at load every wire is judged once against the switches'
  // defaults. A firing wire asserts its engage action; one that does not fire
  // asserts its disengage action only where that engages (an inverting 7/4
  // wire holds a unison-off's destination on). Off: nothing is asserted
  // until a switch moves.
  bool loadSettle = true;
  // Code7Momentary: a wire that stops firing with disengage action 7 releases
  // a non-latching destination and leaves a latching one where it is (7 as
  // the engage action, the inverting 7/4 wire, still disengages). One reading
  // for what the legacy
  // network handles as three special cases, all of them a 7 into a latching
  // switch doing nothing: a closing gate keeping Oloron's blower on (#263),
  // Azzio's 2/7 Sesquialtera halves (#546), a momentary reset leaving its
  // setting (#1146); while a piston's momentary trigger still lets go.
  // Alessandria's blower (141 -> 100 gated by "Blower init 1", 1/7) goes out
  // at start-up without it. Hauptwerk's own meaning of 7 is unconfirmed.
  bool code7Momentary = true;
  // StartPulse: once loaded, the organ's start signal fires: every control
  // with stage switches that no linkage drives and no image draws moves to
  // its top (Nancy's __DelayBlower, Alessandria's blower init, #1183).
  // Widening it to "any undriven, undrawn control feeding a delay moves end
  // to end" was tried and rejected on the Sherborne trace: it moved
  // "fixed Value 0" and every pipe delay with it.
  bool startPulse = true;
  // TimedStart: Willis ramps run in time from the load, from their
  // destination's default, as at power-on; inertia linkages settle at once
  // until the organ is live. This is the start signal of the sets at hand,
  // structurally: "Hidden On" (127) drives "Hidden OffToOn" (0) through a
  // stiff inertia linkage, so the pair stands at its end state at once, and
  // the delays it feeds ramp in their own times: Alessandria's
  // "__DelayInit" ramps (50 ms, 100 ms) land "Blower init 1" before
  // "Blower init 2" with no sorting (#1183), while Sherborne's pipe delays,
  // fed by "Hidden OnToOff" falling, stay shut. Timing the inertia pair too
  // opened every Sherborne pallet at load; timing nothing left Alessandria's
  // blower off.
  bool timedStart = true;
  // NamedStartPair (off): the legacy start-up's name match on the "Hidden
  // OffToOn"/"Hidden OnToOff" pair (#263), put at rest and moved at once.
  // Unneeded with TimedStart, kept for A/B.
  bool namedStartPair = false;
  // RampOrder: with TimedStart off, a timed linkage settles at once at load,
  // but lands after the other moves of its instant, in the order of its own
  // ramp time (Willis ms per step; inertia 1/sqrt(accel)), and what it sets
  // off follows before the next one lands: the legacy engine sorts its staged
  // controls by ramp time for the same end (#1183).
  bool rampOrder = true;
  // SharedHold: a momentary switch that several plain wires (engage 1,
  // disengage 2) feed stays in while any of them fires: a wire letting go
  // leaves it to the others. Sets on one publisher's template feed each
  // ventil's slider from its pedal, which starts engaged, and from an
  // "( init. )" switch the start-up bellows control engages and releases on
  // its way up. Read wire by wire, the release took the slider out with its
  // pedal still down: Beziers and Chalons came up with the Grand Orgue
  // silent, Stralsund with every Ventil shut (#1535).
  bool sharedHold = true;

  // The defaults, less those MP_NETWORK_RULES turns off ("-name") and plus
  // those it turns on ("+name").
  static NetworkRules fromEnvironment();
};

// A coupler of the program's own (the player's couplers, bass and melody
// couplers, #722, #1242), as a key action the organ never declared: a key
// played on `keyboard` sounds `srcDivision` at its note plus `shift` while
// `switchId` is engaged. `extreme` limits it to the lowest (1) or highest (2)
// key held on that keyboard; 0 carries every key. Not chained: it starts at
// the keyboard played, as a console's couplers do.
struct ProgramCouplerSpec {
  Id switchId = 0;
  Id keyboard = 0;
  Id srcDivision = 0;
  int shift = 0;
  int extreme = 0;
};

class OrganNetwork {
public:
  enum class Kind { Legacy, Event };
  virtual ~OrganNetwork() = default;
  virtual Kind kind() const = 0;

  // ---- switches ----
  // Build from a model: every switch at its declared default, and the wires
  // that fire at that state asserting what they assert.
  virtual void resetSwitches(const OrganModel& model) = 0;
  // Move a switch and let the change travel; everything it reached is in
  // lastChanges(), in the order it moved.
  virtual void set(Id switchId, bool engaged) = 0;
  // Switches nothing may engage (a demo's locked stops).
  virtual void holdOff(std::unordered_set<Id> switches) = 0;
  virtual bool engaged(Id switchId) const = 0;
  virtual const std::unordered_set<Id>& engagedSwitches() const = 0;
  // Adds the switches moved since it was last asked to `moved`, within the
  // room it has, and says whether that is all of them: false when a copy of
  // engagedSwitches() has to be made anew.
  virtual bool takeMoved(std::vector<Id>& moved) {
    (void)moved;
    return false;
  }
  virtual const std::vector<std::pair<Id, bool>>& lastChanges() const = 0;
  virtual size_t linkageCount() const = 0;
  virtual bool lastChangeRanAway() const = 0;

  // ---- continuous controls ----
  // Every control at its default. Timed linkages into `waitForTime` wait for
  // setTimed(true) (ContinuousControlBank::reset).
  virtual void resetControls(const OrganModel& model, const std::unordered_set<Id>* waitForTime) = 0;
  virtual void setValue(Id controlId, int value) = 0;
  virtual void setExact(Id controlId, double value, double wakeStep = 1.0 / 8.0) = 0;
  virtual int value(Id controlId) const = 0;
  virtual double readingOf(Id controlId) const = 0;
  virtual double normalised(Id controlId) const = 0;
  virtual double shutterFor(const Enclosure& e) const = 0;
  // Carry the controls along their linkages. `engagedSwitches` is the state
  // the conditions read; the event network reads its own and ignores it.
  virtual void propagate(Id pinned, const std::unordered_set<Id>* engagedSwitches) = 0;
  virtual void setTimed(bool on) = 0;
  virtual bool timed() const = 0;
  // Let `seconds` pass on the network's clock.
  virtual void advance(double seconds) = 0;
  virtual bool moving() const = 0;

  // ---- stage switches ----
  // Whether the network moves the switches its continuous controls' stages
  // name. Off inside the processor, which fires them itself
  // (fireMovedStages); on in the trace simulator.
  virtual void setDrivesStages(bool on) = 0;

  // ---- keys ----
  // A key of a keyboard goes down or comes up. The processor walks its own
  // key paths and does not call these yet; the trace simulator does.
  virtual void keyDown(Id keyboardId, int midiNote, int velocity) = 0;
  virtual void keyUp(Id keyboardId, int midiNote) = 0;
  // Every key up at once (a panic).
  virtual void releaseAllKeys() = 0;
  // Keys that move in one instant, settled once: while held, keyDown and
  // keyUp only record the key, and settleKeys() sounds them all. A key that
  // moves twice settles what came before, so a restrike still restrikes.
  virtual void holdKeySettle(bool hold) { (void)hold; }
  virtual void settleKeys() {}
  // The program's own couplers (ProgramCouplerSpec), after resetSwitches().
  // The legacy network's are the processor's CouplerMatrix's.
  virtual void setProgramCouplers(const std::vector<ProgramCouplerSpec>& couplers) { (void)couplers; }
  // Report every pipe speaking now as starting: for a listener that was not
  // ready to start voices when they began (the organ loading).
  virtual void replaySounding() {}

  // ---- start-up ----
  // The rules for the next reset (NetworkRules); the legacy network keeps
  // its own behaviour and ignores them.
  virtual void setRules(const NetworkRules& rules) { (void)rules; }
  // The organ is loaded: fire its start signal (NetworkRules::startPulse).
  // The legacy network's start-up is the processor's own and runs there.
  virtual void startUp() {}

  // ---- time and reporting ----
  virtual double now() const = 0;
  void setListener(NetworkListener* l) { listener_ = l; }
  NetworkListener* listener() const { return listener_; }

protected:
  NetworkListener* listener_ = nullptr;
};

std::unique_ptr<OrganNetwork> makeOrganNetwork(OrganNetwork::Kind kind);
// MP_EVENT_NETWORK in the environment, for tests and the command line: 1 the
// event network, 0 the classic one, -1 when it is not set (the setting decides).
int networkFromEnvironment();
const char* organNetworkName(OrganNetwork::Kind kind);

} // namespace mp
