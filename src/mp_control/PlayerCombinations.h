// The player's own pistons: generals, divisionals, cancels and a stepper that
// exist on every organ, whatever its file declares.
//
// An organ file declares the pistons its builder put on the console, and
// CombinationSystem runs those. Plenty of organs declare few or none, or
// declare them and never draw them, and then a player has nowhere to keep a
// registration. These are the program's, the way a console's setter system
// belongs to the console rather than to the pipework: the same on every organ,
// captured with the same setter, saved per organ in the player's own data.
//
// What they capture is the registration and nothing else -- the stops, the
// couplers and the tremulants. Not the blower, not a noise, not a page switch:
// a general cancel that stopped the blower would be a very bad piston.
//
// A divisional covers one division: its stops, the couplers that feed it, and
// the tremulant that shakes it. A coupler or tremulant whose division the file
// does not make clear belongs to the generals only.
//
// JUCE-free and engine-free: it decides what a piston means and hands back the
// changes, the way CombinationSystem does, and the processor applies them.
#pragma once
#include "../mp_core/OrganModel.h"

#include <functional>
#include <string>
#include <map>
#include <vector>

namespace mp {

// The division a player plays a division from: the one the Combinations
// window shows a row for. A set may split one manual's pipework over several
// divisions, and its divisionals belong to the first of them (#1523).
Id playedDivision(const OrganModel& model, Id div);

// The division a keyboard plays: the file's hint, or failing that the division
// that lists the keyboard as its own, the lowest of several; 0 for none.
Id divisionOfKeyboard(const OrganModel& model, Id keyboard);

class PlayerCombinations {
public:
  // One thing a registration can hold. A stop is recalled as a stop, so it
  // moves its knob the way the stop list does; a coupler or tremulant is its
  // player-facing switch.
  enum class ElementKind { Stop, Switch };
  struct Element {
    ElementKind kind = ElementKind::Stop;
    Id id = 0;
    Id divisionId = 0;  // 0: reached by generals only
    std::string name;
    // A bass or a melody coupler: a key action that carries the lowest or
    // the highest key held.
    bool bassOrMelody = false;
    // A unison off: drawn, it silences its division's own keys (#1515). No
    // ready-made Tutti or crescendo step draws one.
    bool unisonOff = false;
    // Chooses what other stops sound (#1805): a score mark sets it before
    // them, and no ready-made registration draws it.
    bool selects = false;
    // What a cancel does to it, from its switch: 0 off, 1 drawn, -1 left.
    int cancelState = 0;
    // The player keeps it on (#1832): no piston, cancel, sequencer step or
    // crescendo step here moves it. Set with setKeptOn.
    bool keptOn = false;
  };
  struct Division {
    Id divisionId = 0;
    std::string name;
  };
  struct Change {
    ElementKind kind = ElementKind::Stop;
    Id id = 0;
    bool engage = false;
  };

  // A stored registration: one flag per element, in elements() order.
  // Nothing drawn with `set` true is a registration of nothing, which recalls
  // as a cancel; `set` false is a piston nobody has captured, which does
  // nothing at all rather than silently clearing the organ.
  //
  // Every registration is sized once, at reset. A piston pressed on a console
  // captures on the audio thread while the window reads the same pistons on
  // the message thread, so nothing here may reallocate after load.
  struct Registration {
    bool set = false;
    std::vector<char> drawn;
  };

  static constexpr int kDefaultGenerals = 10;
  static constexpr int kDefaultDivisionals = 5;
  static constexpr int kMaxGenerals = 100;
  static constexpr int kMaxDivisionals = 20;
  // Memory levels of the divisionals: level 1 is the bank every file holds,
  // levels 2 to kMaxLevels are banks of their own, all sized at reset.
  static constexpr int kMaxLevels = 40;
  static constexpr int kMaxFrames = 999;
  // Reversible pistons (#1329): enough for a Launchpad's 80 pads and a
  // console's toe studs.
  static constexpr int kMaxReversibles = 100;

  // A knob that chooses what other stops sound (#1805): Hereford's Clarinet
  // has a "16" beside it, and draws the 8' or the 16' ranks by it. It works no
  // stop, coupler or tremulant of its own; the wires of a stop wait on it.
  struct Selector {
    Id switchId = 0;
    Id stopId = 0;       // one of the stops it chooses among
    int stops = 0;       // how many wait on it
    bool both = false;   // some play while it is off and others while it is on
    bool stored = false; // the organ's own generals store it
  };
  static constexpr int kMaxSelectedStops = 3;
  // Every switch wired so, before collect() keeps those that choose for a few
  // stops: a microphone or a compass switch gates most of an organ.
  static std::vector<Selector> selectors(const OrganModel& model, const std::function<Id(Id)>& playerSwitch);

  // What the organ offers to register. `playerSwitch` maps an internal switch
  // to the one a player moves (identity when there is none).
  //
  // `onConsole` says whether a player can reach an element. On a drawn
  // console only what has a drawstop is registration: sets keep machinery in
  // stops and switches nobody draws -- Vasvar sounds its key action through
  // five stops called DivisionKeyAction_01..05, always on -- and a general
  // cancel must not reach them. Null takes everything, which is right for an
  // organ with no console artwork, where the stop list is the console.
  static std::vector<Element> collect(const OrganModel& model,
                                      const std::function<Id(Id)>& playerSwitch,
                                      const std::function<bool(const Element&)>& onConsole = nullptr);
  // The divisions that get divisionals: those holding at least one element,
  // in the organ's order (pedal first, then by manual number).
  static std::vector<Division> divisionsOf(const OrganModel& model,
                                           const std::vector<Element>& elements);
  // A row's place on a console, by manual and not by division number (#1558):
  // the manual, plus 1000 for each row of the same manual before it, lowest
  // division number first. The first row of a manual keeps the manual's own
  // number. -1 for a division with no manual or no row.
  static int manualSlot(const OrganModel& model, const std::vector<Division>& rows, Id division);
  // The row at a slot, 0 when the organ has none there.
  static Id divisionAtSlot(const OrganModel& model, const std::vector<Division>& rows, int slot);

  // Sized from the start, so the window can ask about pistons before any
  // organ has loaded.
  PlayerCombinations() { reset({}, {}); }
  void reset(std::vector<Element> elements, std::vector<Division> divisions);
  // Another for the same organ with nothing stored, the player's choices for
  // it kept: a combination set is read into it beside the one in use.
  PlayerCombinations emptyTwin() const;
  // That one in the place of `before`, with the audio held: a flash under way
  // keeps what was lit before it, no longer true here.
  void replaces(const PlayerCombinations& before) { litMoves_ = before.litMoves_ + 1; }
  const std::vector<Element>& elements() const { return elements_; }
  const std::vector<Division>& divisions() const { return divisions_; }

  // Whether pistons and sequencer steps leave the bass and melody couplers
  // as they are: not stored, not recalled, as on consoles where these belong
  // to the player's hands. The cancels still push them in. Off by default.
  void setLeaveBassAndMelody(bool on) { leaveBassAndMelody_ = on; }
  bool leaveBassAndMelody() const { return leaveBassAndMelody_; }
  // Which elements the player keeps on (#1832), such as a Barker machine: a
  // piston stores where they stand, and nothing here moves them.
  void setKeptOn(const std::function<bool(const Element&)>& kept);

  int generalCount() const { return generalCount_; }
  int divisionalCount() const { return divisionalCount_; }
  void setGeneralCount(int n);
  void setDivisionalCount(int n);
  // The general count one step up (`direction` 1) or down (-1): by one up
  // to ten, so a console with six or eight generals has exactly those, and
  // by whole rows of ten above that.
  static int steppedGeneralCount(int count, int direction);

  // --- pistons ----------------------------------------------------------
  // `isEngaged` reads the live console for an element. Captures return false
  // for a piston that does not exist.
  using Reader = std::function<bool(const Element&)>;
  bool captureGeneral(int n, const Reader& isEngaged);
  bool captureDivisional(Id divisionId, int n, const Reader& isEngaged);
  // The same, from elsewhere (a GrandOrgue settings file): stored without
  // lighting the piston or moving the sequencer. A general beyond the count
  // shown raises the count.
  bool storeGeneral(int n, const Reader& isEngaged);
  bool storeDivisional(Id divisionId, int n, const Reader& isEngaged);
  bool storeFrame(int oneBased, const Reader& isEngaged);
  void recallGeneral(int n, std::vector<Change>& out) const;
  void recallDivisional(Id divisionId, int n, std::vector<Change>& out) const;
  void generalCancel(std::vector<Change>& out) const;
  void divisionalCancel(Id divisionId, std::vector<Change>& out) const;

  bool generalSet(int n) const;
  // A general's name, chosen by the player (#1214): "Tutti", "Plenum",
  // "Adagio". Empty for none. Kept with the registrations, so a set made
  // for a piece keeps its own names. Read and written on the message thread.
  const std::string& generalName(int n) const;
  void setGeneralName(int n, std::string name);
  // A general back to unused (#1221): nothing stored, no name, unlit.
  void clearGeneral(int n);
  bool divisionalSet(Id divisionId, int n) const;
  // A divisional's name, as a general's (JPIL04, #1221): "Cornet", "Plein
  // jeu". Empty for none. Kept with the registrations.
  const std::string& divisionalName(Id divisionId, int n) const;
  void setDivisionalName(Id divisionId, int n, std::string name);
  // A divisional back to unused, as clearGeneral.
  void clearDivisional(Id divisionId, int n);
  // Whether any divisional shown has a name, which widens all their pistons.
  bool anyDivisionalNamed() const;
  // The memory level the divisionals work at, from 1: their own level with
  // Own level on, else 1, the one bank, whatever the level of the generals
  // (#1655). Every divisional call here reads and writes the bank of this
  // level.
  int memoryLevel() const;
  // The level of the frame the stepper is on, as above, whatever the
  // divisionals use.
  int generalLevel() const;
  // Divisionals with a level of their own (#1640): their own up and down
  // move it, and the generals' level leaves it alone. Off, they work at the
  // generals' level. The level starts at 1 at every reset.
  void setOwnDivisionalLevels(bool on) { ownLevels_ = on; }
  bool ownDivisionalLevels() const { return ownLevels_; }
  int ownDivisionalLevel() const { return ownLevel_; }
  // One level up or down, 1 to kMaxLevels; false at either end.
  bool stepOwnDivisionalLevel(int by);
  // The level size now, in frames, or 0 with levels off. Read at every call,
  // so the setting is never out of step.
  void setLevelSource(std::function<int()> source) { levelSource_ = std::move(source); }
  // Whether a piston or sequencer step never set cancels what it could set
  // (#1536). Nothing given, or false: it leaves the stops as they are (#1692).
  void setEmptyCancels(std::function<bool()> source) { emptyCancels_ = std::move(source); }
  // The divisional pressed last, while its lamp is lit at this level; 0 when
  // a general, a cancel or a level change has moved on.
  int lastDivisional() const;
  // The piston whose registration was recalled or captured last, which is the
  // one a console lights. 0 when the registration has since moved on.
  int litGeneral() const { return litGeneral_; }
  // Which pistons are lit, kept while an empty piston flashes and put back
  // after (#1692). `moves` counts the registration's moves that unlit them.
  struct LitState {
    int general = 0;
    std::vector<int> divisional, level;
    std::vector<char> scoped;
    int lastDivisional = 0;
    unsigned moves = 0;
  };
  void saveLit(LitState& to) const;
  // Back to `from`, unless the registration moved since it was saved: then
  // the pistons stay as that move left them.
  void restoreLit(const LitState& from);
  // After the empty piston's own lamp lights: that lighting is not a move
  // that keeps `to` from coming back.
  void markLit(LitState& to) const { to.moves = litMoves_; }
  int litDivisional(Id divisionId) const;
  // A hand-drawn change in one division: the general no longer describes the
  // console, and that division's divisional no longer describes the division.
  // The other divisions' pistons still describe theirs and stay lit (#979).
  // kEveryDivision unlights them all; 0 is an element only generals reach.
  static constexpr Id kEveryDivision = -1;
  void registrationMoved(Id divisionId = kEveryDivision);
  // Whether a lit piston stays lit through hand-drawn changes, until another
  // piston, a cancel or the sequencer moves the registration (#1117). Off by
  // default: a hand-drawn change unlights it, as above.
  void setKeepLit(bool on) { keepLit_ = on; }
  bool keepLit() const { return keepLit_; }
  // Every lamp out, whatever keepLit says: a cancel was pressed.
  void unlight() { unlightDivisions(kEveryDivision); }
  // Light the piston just recalled.
  void lightGeneral(int n);
  void lightDivisional(Id divisionId, int n);

  // --- stepper ----------------------------------------------------------
  // Frames 1..kMaxFrames, every one of them there from the start, set or
  // not, as on GrandOrgue's setter (#1245): stepping goes to the next frame
  // whatever it holds, and an empty frame recalls nothing, so the stops stay
  // as they are. Its place is kept: storing into frame 010 with 000 to 004
  // set needs no frames inserted, and moves none.
  int frame() const { return frame_; }
  // A level chosen by its button moves no stop (#1655): the place waits at
  // the level's first frame until a general or a step recalls one.
  bool chooseLevel(int firstFrame);
  // The frame was recalled or stored, and not only reached by its level.
  bool frameRecalled() const { return frame_ >= 1 && !levelOnly_; }
  int lastUsedFrame() const;
  bool frameSet(int oneBased) const;
  // Back to before the first frame; no stop moves (#1818). False when there.
  bool leaveFrames() {
    if (frame_ == 0) return false;
    frame_ = 0;
    levelOnly_ = false;
    return true;
  }
  bool stepNext(bool capturing, const Reader& isEngaged, std::vector<Change>& out);
  bool stepPrev(bool capturing, const Reader& isEngaged, std::vector<Change>& out);
  bool gotoFrame(int oneBased, bool capturing, const Reader& isEngaged,
                 std::vector<Change>& out);
  // A frame as a player reads it: numbered from 000, as GrandOrgue's setter
  // numbers them, so frame n here is shown as n - 1.
  static int shownNumber(int frame) { return frame - 1; }
  // As GrandOrgue's setter: Insert copies the current frame into a new one
  // after it, and Delete takes the current one out; later frames move with
  // them. The current frame stays where it is.
  bool insertFrame();
  bool deleteFrame();

  // --- crescendo --------------------------------------------------------
  // The player's crescendo, for an organ that has none of its own (JPIL04,
  // #1221): steps 1 to kCrescendoSteps, as on GrandOrgue's setter, each a
  // registration. It adds to what the hands drew, as GrandOrgue's crescendo
  // does: a step draws what it holds and the hands have not, and going back
  // retires only what the crescendo drew. A step never set takes the nearest
  // set step below it, so steps 1, 8, 16, 24 and 32 are enough to start.
  static constexpr int kCrescendoSteps = 32;
  int crescendoStep() const { return crescendoStep_; }
  bool crescendoSet(int step) const;
  int crescendoSetCount() const;
  // Move to a step, 0 being closed, and hand back the changes.
  void moveCrescendo(int step, const Reader& isEngaged, std::vector<Change>& out);
  // Store what is drawn into a step. What it holds then counts as the
  // crescendo's own, so closing the pedal retires it.
  bool captureCrescendo(int step, const Reader& isEngaged);
  bool storeCrescendo(int step, const Reader& isEngaged);
  void clearCrescendo(int step);
  // The pedal's value (0 to 127) as a step: 0 closed, and 1 to 32 in equal
  // parts of the travel above it.
  static int crescendoStepOf(int value);

  // Reversible pistons (#1329). One is set as a general is, to what is drawn:
  // that is its scope. Pressed, it draws what of its scope is off; once all
  // of its scope is on, it pushes in what it drew itself and leaves what the
  // player drew. A scope of one element is a plain toggle. Nothing outside
  // its scope ever moves.
  bool captureReversible(int n, const Reader& isEngaged);
  void fireReversible(int n, const Reader& isEngaged, std::vector<Change>& out);
  bool reversibleSet(int n) const;
  void clearReversible(int n);
  // A player's name for the button (D#1725), such as Tirasse I / P. Empty
  // shows its number. Empty clears it, as it clears a general's.
  const std::string& reversibleName(int n) const;
  void setReversibleName(int n, std::string name);
  // Lit while all of its scope is on, as a toggle shows it is in.
  bool reversibleLit(int n, const Reader& isEngaged) const;
  // How many the window and the console show: none until the player asks,
  // in tens as the generals.
  int reversibleCount() const { return reversibleCount_; }
  void setReversibleCount(int n);

  // Scoped pistons (D#1653). Each has a scope, the controls it may move, and
  // a registration of those controls. Set scope stores what is drawn as the
  // scope; Set stores the drawn state of the scope's controls; a press moves
  // the scope's controls to that and leaves every other control alone. One
  // scope serves every memory level; the registration is the divisional
  // level's, so the levels of the generals leave it alone.
  static constexpr int kMaxScoped = 100;
  static constexpr int kScopedPerRow = 10;
  int scopedCount() const { return scopedCount_; }
  void setScopedCount(int n);
  bool setScope(int n, const Reader& isEngaged);
  bool scopeSet(int n) const;
  bool captureScoped(int n, const Reader& isEngaged);
  bool scopedSet(int n) const;
  void recallScoped(int n, std::vector<Change>& out) const;
  // The changes that draw the scope and put every other control off: what
  // Show scope draws. Nothing for a piston with no scope.
  void drawScope(int n, std::vector<Change>& out) const;
  // Whether an element is in a piston's scope.
  bool inScope(int n, size_t element) const;
  void clearScoped(int n);
  void lightScoped(int n);
  bool scopedLit(int n) const;
  // A label for each row of ten, as a reminder of how the rows are used:
  // "Swell", "Reeds off". Empty for none.
  const std::string& scopedRowName(int row) const;
  void setScopedRowName(int row, std::string name);
  // A player's name for one scoped piston (D#1725), such as Appel Anches.
  const std::string& scopedName(int n) const;
  void setScopedName(int n, std::string name);

  // --- persistence ------------------------------------------------------
  std::string toText() const;
  bool fromText(const std::string& text);
  void clearAll();

  static std::string keyOf(const Element& e);

  // --- ready-made registrations (#1221) ------------------------------------
  // Graded registrations built from the stop names, as the PP to Tutti
  // buttons of a digital organ: PP, P, MF, F, Plein jeu, Tutti. Each stop is
  // read through the stop-name dictionary (family and footage, in several
  // languages); the main manual is the one with the most stops, the pedal the
  // division `keyboardOf` gives 0. A level holds the one before it:
  //   PP         a soft stopped flute 8' on a manual, a soft 16' in the pedal
  //   P          a flute 8' on the main manual too, a flute 8' in the pedal
  //   MF         the main manual's principal 8' and a flute 4', a 4' on the
  //              others, the pedal's 8' principal
  //   F          the principal chorus to 2' on every manual, the pedal's 16'
  //   Plein jeu  the mixtures and the principals' mutations
  //   Tutti      every stop but celestes and percussion, every coupler; no
  //              tremulant
  // `isTremulant` says which switch elements are tremulants; the others are
  // couplers. Nothing here stores anything: the processor fills only the
  // generals not yet set.
  struct Suggestion {
    std::string name;
    std::vector<char> drawn;  // one flag per element, in elements() order
    // The elements the suggestion leaves as they are (#1221): stops whose
    // name says no family (a blower, a motor, bells). A fixed combination
    // keeps what they are when it is filled, so PP does not stop the wind.
    std::vector<char> kept;
  };
  static std::vector<Suggestion> suggestRegistrations(const std::vector<Element>& elements,
                                                      const std::function<int(Id)>& keyboardOf,
                                                      const std::function<bool(Id)>& isTremulant);
  // Fills every crescendo step from the ready-made registrations, in order,
  // each step adding a few stops, from PP up to Tutti. Only when no step is
  // set yet; false otherwise.
  bool fillCrescendo(const std::vector<Suggestion>& graded);

private:
  std::vector<Element> elements_;
  std::vector<Division> divisions_;
  int generalCount_ = kDefaultGenerals;
  int divisionalCount_ = kDefaultDivisionals;
  // Index 0 unused, so a piston's number is its index.
  std::vector<Registration> generals_;
  std::vector<std::string> generalNames_;  // by number, as generals_
  std::map<std::pair<Id, int>, std::string> divisionalNames_;  // by division and number
  std::vector<Registration> frames_;
  std::vector<Registration> crescendo_;  // by step, index 0 unused
  std::vector<char> crescendoDrew_;      // by element: drawn by the crescendo
  int crescendoStep_ = 0;
  std::vector<Registration> reversibles_;  // by number, index 0 unused
  // By number, then element: drawn by that reversible. Sized at reset.
  std::vector<std::vector<char>> reversibleDrew_;
  int reversibleCount_ = 0;
  // By number, index 0 unused: the scope (set and drawn flags) and the
  // registration within it. Sized at reset.
  std::vector<Registration> scopes_;
  std::vector<Registration> scoped_;
  std::vector<char> scopedLit_;
  std::vector<std::string> scopedRowNames_;
  std::vector<std::string> reversibleNames_;  // by number, index 0 unused
  std::vector<std::string> scopedNames_;      // by number, index 0 unused
  int scopedCount_ = 0;
  // divisionIndex * (kMaxDivisionals + 1) + piston
  std::vector<Registration> divisionals_;
  std::vector<int> litDivisional_;  // by division index
  std::vector<int> litLevel_;       // by division index: the level it was lit at
  int lastDivisional_ = 0;
  bool ownLevels_ = false;
  int ownLevel_ = 1;
  // Levels 2 to kMaxLevels: (divisionIndex * (kMaxLevels - 1) + level - 2) *
  // (kMaxDivisionals + 1) + piston
  std::vector<Registration> levelDivisionals_;
  std::function<int()> levelSource_;
  std::function<bool()> emptyCancels_;
  int frame_ = 0;
  bool levelOnly_ = false;  // frame_ is a level's first place, recalled by nothing yet
  int litGeneral_ = 0;
  unsigned litMoves_ = 0;  // the moves that unlit pistons (LitState)
  bool leaveBassAndMelody_ = false;
  bool keepLit_ = false;
  void unlightDivisions(Id divisionId);
  // Not stored: a piston holds nothing for it.
  bool unstored(const Element& e) const { return leaveBassAndMelody_ && e.bassOrMelody; }
  // Not moved by a piston, a step or the crescendo.
  bool left(const Element& e) const { return e.keptOn || unstored(e); }

  int divisionIndex(Id divisionId) const;
  Registration* divisional(Id divisionId, int n);
  const Registration* divisional(Id divisionId, int n) const;
  // The slot of a piston at a level, whatever the count shown.
  Registration* slotOf(int divisionIndex, int level, int n);
  Registration* divisionalAt(Id divisionId, int level, int n);
  // A name's key within divisionalNames_: the piston's number at level 1, the
  // number plus a bank of kMaxDivisionals + 1 for each level above.
  static int nameKey(int level, int n) { return (level - 1) * (kMaxDivisionals + 1) + n; }
  void setDivisionalNameAt(Id divisionId, int level, int n, std::string name);
  void captureInto(Registration& r, Id divisionScope, bool all,
                   const Reader& isEngaged) const;
  bool emptyCancels() const { return emptyCancels_ && emptyCancels_(); }
  void recallInto(const Registration& r, Id divisionScope, bool all,
                  std::vector<Change>& out) const;
  bool fireFrame(int oneBased, bool capturing, const Reader& isEngaged,
                 std::vector<Change>& out);
};

} // namespace mp
