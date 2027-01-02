// Pistons: recall a registration, capture one, cancel everything.
//
// A combination is a list of switches and the state each should be in. Pressing
// its piston sets them; pressing it with the setter held stores what is
// currently drawn instead. That is the whole mechanism, and it is the one part
// of an organ that is genuinely the player's rather than the builder's — so
// what a player captures is saved beside their MIDI map, in their own data,
// and never written back into the sample set.
//
// How a piston is wired to its combination is the only surprising part.
// Hauptwerk lets a combination name its `ActivatingSwitchID` outright, and
// Nancy does that for its crescendo steps. But an organ with ordinary generals
// usually names nothing: the combination's TYPE code says which piston it is
// (101 is "General 01", 100 is "General cancel"), and the switch that fires it
// is the one whose DefaultInputOutputSwitchAsgnCode matches. Lemmer wires all
// ten of its console pistons that way.
//
// This is JUCE-free and holds no state the audio thread needs, so it can be
// tested against a hand-built model in the fast loop.
#pragma once
#include "../mp_core/OrganModel.h"

#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mp {

class CombinationSystem {
public:
  // What a recall does to one switch. The system does not touch switches
  // itself: it hands them back, because setting one has to go through the
  // organ's own wiring, which lives in SwitchNetwork.
  struct Change {
    Id switchId = 0;
    bool engage = false;
  };

  void reset(const OrganModel& model);

  // Which combination this switch fires, or 0. Built once at reset.
  Id combinationForSwitch(Id switchId) const;
  // Every switch that fires a combination, so a console can tell a piston from
  // a drawstop without asking what it does.
  const std::unordered_map<Id, Id>& activatingSwitches() const {
    return bySwitch_;
  }

  // Recall: what this combination wants every switch it controls to be.
  // Respects the combination's own permissions — a cancel may only disengage,
  // and a fixed combination may only engage — so a piston that is allowed to
  // do neither returns nothing rather than silently doing both.
  void recall(Id combinationId, std::vector<Change>& out) const;

  // Capture: store the current state of every switch this combination watches.
  // `isEngaged` reads the live console. Does nothing to a combination the
  // organ marks as fixed, which is what "fixed" means.
  bool capture(Id combinationId, const std::function<bool(Id)>& isEngaged);
  // A registration brought from elsewhere (a GrandOrgue settings file): the
  // switches it names, each drawn or retired, in place of what was stored.
  // It may name switches the organ's definition does not list for this
  // piston; recall moves those too, and capture stores them. What it does not
  // name the piston leaves alone, until a capture.
  bool store(Id combinationId, const std::vector<std::pair<Id, bool>>& states);

  // Setter mode: while this is on, pressing a piston stores instead of
  // recalling. It is a switch on the console like any other; the caller says
  // when it moves.
  void setCaptureMode(bool on) { captureMode_ = on; }
  bool captureMode() const { return captureMode_; }

  // Memory switches (CombinationElement::memorySwitchId): switches the organ
  // shows the stored states on, a crescendo page's cells. A cell moved by the
  // player changes the element it holds; true when anything changed, so the
  // caller saves. Audio thread: nothing here allocates.
  bool memoryMoved(Id switchId, bool engaged);
  bool isMemorySwitch(Id switchId) const { return byMemory_.count(switchId) != 0; }
  // Each memory switch and the state it should show: every one, or those of
  // one combination after it has captured.
  void memoryStates(std::vector<Change>& out) const;
  void memoryStatesOf(Id combinationId, std::vector<Change>& out) const;

  size_t combinationCount() const { return stored_.size(); }
  // How many combinations hold at least one engaged switch — the honest
  // measure of whether a player has anything saved.
  int programmedCount() const;

  // Persistence. A flat text form, deliberately not the organ file: what a
  // player captures is theirs, and the sample set is read-only.
  std::string toText() const;
  bool fromText(const std::string& text);

private:
  const OrganModel* model_ = nullptr;
  enum class State : char { Off, On, Left };  // Left: the piston does not move it
  static State stateOf(bool engaged) { return engaged ? State::On : State::Off; }
  // Stored state per combination, keyed by controlled switch. Seeded from the
  // organ's own InitialStoredStateIsEngaged and replaced by capture. Every
  // switch a capture stores is here before it: a piston pressed on the console
  // captures on the audio thread.
  std::unordered_map<Id, std::unordered_map<Id, State>> stored_;
  // What store() named beyond the definition's list, in a fixed order.
  std::unordered_map<Id, std::vector<Id>> extras_;
  std::unordered_map<Id, Id> bySwitch_; // activating switch -> combination
  // Memory switch -> the elements it holds: combination, controlled switch,
  // and whether the element inverts on the way out.
  struct Held {
    Id combinationId = 0;
    Id controlledSwitchId = 0;
    bool invert = false;
  };
  std::unordered_map<Id, std::vector<Held>> byMemory_;
  bool captureMode_ = false;
};

} // namespace mp
