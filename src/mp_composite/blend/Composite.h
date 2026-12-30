// The composite the player builds: sources, divisions, stops drawn from the
// sources' ranks, couplers, pistons and the console's settings. Plain values,
// so an undo step is a copy. Kept in <Name>.mpcomposite beside the definition
// the compiler writes; no definition row lives here.
#pragma once

#include "../source/SourceOrgan.h"
#include "Sound.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace composite {

// The organs in use, opened, by the number the composite gives each.
using SourceShelf = std::map<int, std::shared_ptr<const SourceOrgan>>;

// A folder of samples a GrandOrgue composite names, "Data - Friesach", and the
// archive of the set it was unpacked from: the same files, there in an
// installation package.
struct UnpackedFolder {
  std::string name, archive;
};

// One microphone position of a source, "front" or "rear"; the name is empty
// for ranks that state none.
struct Position {
  std::string name;
  bool on = true;        // off: its ranks are neither loaded nor played
  double levelDb = 0.0;
  int group = 0;         // the sound group it plays in; 0 for a slider of its own
};

// Positions of several organs under one slider and on one output.
struct SoundGroup {
  int id = 0;
  std::string name;
  double levelDb = 0.0;
  int output = 0;        // a stereo pair of the sound card, 1 the first; 0 as the player has it
  Sound sound;
};

struct SourceRef {
  int id = 0;
  std::string name;
  std::string path;     // the definition, or the archive holding it
  std::string inside;   // the definition's path in the archive; empty for a file
  std::string format;
  long long organId = 0;
  double levelDb = 0.0, cents = 0.0;
  double pitchHz = 0.0;       // the A it was recorded at, where the player says; 0: its definition's
  bool samplePitch = false;   // a GrandOrgue source: tune each pipe by the pitch written in its file
  std::vector<UnpackedFolder> folders;
  Sound sound;
  std::vector<Position> positions;  // those the player set; any other is on, at 0 dB
  Position position(const std::string& name) const;
  Position& setPosition(const std::string& name);
};

// Rank note = key + shift, for keys first .. first + notes - 1.
struct NoteRange {
  int first = 36, notes = 61, shift = 0;
  bool operator==(const NoteRange&) const = default;
};

// One pipe beside its rank.
struct PipeTrim {
  double levelDb = 0.0, cents = 0.0;
  Sound sound;
  bool operator==(const PipeTrim&) const = default;
};

struct RankUse {
  int source = 0;
  long long rank = 0;
  long long tremulantRank = 0;  // recorded with the tremulant on; 0 for none
  std::vector<NoteRange> ranges;
  double levelDb = 0.0, cents = 0.0;
  bool off = false;               // kept, neither loaded nor played
  std::map<int, PipeTrim> pipes;  // by the rank's own note
  Sound sound;
  int group = 0;                  // the perspective it plays in; 0 for that of its position
  bool copied = false;            // made for that perspective, beside the stop's own
};

struct Stop {
  int id = 0;
  std::string name;
  int division = 0;
  std::vector<RankUse> ranks;
  double levelDb = 0.0, cents = 0.0;
  Sound sound;
  std::string family;     // principal, flute, string, reed, mixture, other
  std::string footage;    // "8", "2 2/3"; empty for a mixture that names none
  int cellX = -1, cellY = -1;  // a control the player moved; -1 lets it flow
};

struct Division {
  int id = 0;             // 1 pedal, 2 the first manual, 3 the second ...
  std::string name;
  bool pedal = false;
  int firstNote = 36, keys = 61;
  bool enclosed = false;     // its enclosed ranks answer a shoe
  bool encloseAll = false;   // every rank does, with the standard filter where the source has none
  bool tremulant = true;
  double levelDb = 0.0, cents = 0.0;
  std::string colour;        // "#rrggbb"
  Sound sound;
};

struct Coupler {
  enum class Kind { Plain, UnisonOff, Bass, Melody };
  Kind kind = Kind::Plain;
  int from = 0;    // the division whose keys are played
  int to = 0;      // the division that sounds
  int shift = 0;   // -12, 0, 12
  bool on = false; // drawn on the console and in the definition
  std::string name;
  int id() const;  // stable: the same coupler keeps its number between saves
};

struct Pistons {
  int generals = 40;       // 0 to 100
  int divisionals = 8;     // per division, 0 to 20
  bool cancel = true, set = true, sequencer = true;
  bool reversibles = true; // one per manual, its coupler to the pedal
  bool tutti = false, crescendo = false;
  // The generals and the setter's own on the console too; without, they are in
  // the player's combinations window and on its bar. The divisionals stay
  // under their keyboards.
  bool drawn = false;
};

struct ConsoleSettings {
  int width = 1920, height = 1080;
  std::string style = "tab";    // ivory, ringed, round, tab, stock
  std::string couplers = "tablet";  // tablet, tab, ivory, ringed, round, stock
  int size = 0;                 // the control size in pixels; 0 fits the page
  bool keyboards = true;
  bool pedalLeft = true;        // the pedal's block at the left of the stop field
  std::string order = "source"; // source, pitch
  std::string tint = "division"; // division, family, wood
};

// One tuning for every organ in it. Tuning.h turns it into each pipe's own.
struct Tuning {
  static constexpr const char* kRecorded = "recorded";
  std::string temperament;      // empty: as each definition states; "recorded"; or one for all, by name
  std::vector<double> offsets;  // of one read from a file, twelve from C; empty for a known name
  double pitchHz = 0.0;         // the common A; 0 takes the first organ's
  bool eachPitch = false;       // every organ at its own instead
  bool operator==(const Tuning&) const = default;
};

enum class CouplerGroup { All16, All4, All8, ToPedal, BetweenManuals, UnisonOff, BassMelody };

class Composite {
 public:
  std::string name = "Composite";
  int packageId = 0;     // 800000 to 899999, from the name
  std::vector<SourceRef> sources;
  std::vector<SoundGroup> groups;
  std::vector<Division> divisions;
  std::vector<Stop> stops;     // in console order within each division
  std::map<int, bool> couplerTicks;  // coupler id -> drawn; absent is the default
  Pistons pistons;
  ConsoleSettings console;
  Tuning tuning;
  bool generalTremulant = true;
  bool generalSwell = false;
  Sound sound;                 // of every rank
  bool windAsRecorded = false; // false: one steady wind
  int nextStop = 1, nextSource = 1;
  // Output rank -> its number, so that a control and a saved voicing keep
  // meaning the same pipes after an edit. The compiler adds to it.
  std::map<std::string, int> rankIds;

  // Pedal and `manuals` manuals, 1 to 6.
  static Composite make(const std::string& name, int manuals);

  const SourceRef* source(int id) const;
  SourceRef* source(int id);
  const Division* division(int id) const;
  Division* division(int id);
  const Stop* stop(int id) const;
  Stop* stop(int id);
  std::vector<const Stop*> stopsOf(int division) const;
  int manuals() const;

  // --- operations. Each returns the stops it made; an empty answer with
  // `error` filled is a refusal, and the composite is then unchanged.
  int addSource(const SourceOrgan& organ);
  bool removeSource(int id);   // with every stop part that plays it
  int addManual(const std::string& name = {});
  bool removeManual(int division);  // the last one only; its stops go
  int addStop(const SourceShelf& shelf, int source, long long stopId, int division, std::string& error);
  std::vector<int> addDivision(const SourceShelf& shelf, int source, long long sourceDivision, int division);
  // Every sounding stop: pedal to pedal, manuals in their order; manuals are
  // added up to six, and what is past them joins the last.
  std::vector<int> addOrgan(const SourceShelf& shelf, int source);
  int addRank(const SourceShelf& shelf, int source, long long rankId, int division, std::string& error);
  // A stop's ranks at another pitch: 12 makes an 8' a 4', -12 a 16'.
  int deriveStop(const SourceShelf& shelf, int stopId, int semitones, const std::string& name, std::string& error);
  // Rows of one rank by key: each break names its first key and the pitches
  // sounded from there up, in semitones above the unison. A pitch past the
  // rank's last pipe falls back an octave.
  struct Break {
    int fromKey;
    std::vector<int> semitones;
  };
  int addMixture(const SourceShelf& shelf, int source, long long rankId, int division, const std::string& name,
                 const std::vector<Break>& breaks, std::string& error);
  bool addRankTo(const SourceShelf& shelf, int stopId, int source, long long rankId, std::string& error);
  bool removeStop(int id);
  bool moveStop(int id, int division, int position = -1);
  // --- microphone positions
  SoundGroup* group(int id);
  const SoundGroup* group(int id) const;
  int addGroup(const std::string& name);
  // A perspective of its own: in every stop, the ranks that play in `from` (0:
  // all that play) once more, with a sound and a level of their own. Its
  // number, or 0 when no rank plays there.
  int makePerspective(const SourceShelf& shelf, const std::string& name, int from, double levelDb, const Sound& sound);
  // The perspective a rank plays in: its own, else that of its position; 0 for none.
  int groupOf(const SourceShelf& shelf, const RankUse& u) const;
  // Every level's elements added up for one rank of a stop.
  Sound soundOf(const SourceShelf& shelf, const Stop& s, const RankUse& u) const;
  // All an organ has from one microphone position, as a perspective: stops the
  // composite holds already get those ranks, the others are added with them
  // alone. Its number, or 0 when the organ has nothing from there.
  int importPosition(const SourceShelf& shelf, int source, const std::string& position, int& added);
  // Rank `index` of a stop into another stop, or a copy of it. A stop keeps
  // its last rank.
  bool rankTo(int stop, int index, int to, bool copy);
  bool removeGroup(int id);  // its positions get sliders of their own again
  // One group for each position name, over all the organs that have it.
  bool groupByPosition(const SourceShelf& shelf);
  // Whether the rank is loaded and played.
  bool sounds(const SourceShelf& shelf, const RankUse& u) const;
  // The ranks of these stops recorded from there, played or not. A stop keeps
  // at least one rank.
  bool usePosition(const SourceShelf& shelf, const std::vector<int>& stopIds, const std::string& position, bool on);

  // Names all in capitals become "Voix humaine"; false when none was.
  bool evenNames();

  // Every coupler this many divisions give, ticked or not.
  std::vector<Coupler> couplers() const;
  void tick(const Coupler& c, bool on) { couplerTicks[c.id()] = on; }
  void tick(CouplerGroup group, bool on);

  // --- file
  bool save(const std::string& path, std::string& error) const;
  static bool load(const std::string& path, Composite& out, std::string& error);
  std::string toText() const;
  static bool fromText(const std::string& text, Composite& out, std::string& error);

 private:
  int addMade(Stop stop);
};

// The microphone positions an organ was recorded from, and a rank's own.
class Positions {
 public:
  explicit Positions(const SourceOrgan& organ) : known_(organ.perspectives()) {}
  // Empty when its name states none.
  std::string of(const SourceRank& k) const { return known_.count(k.perspective) != 0 ? k.perspective : std::string(); }
  const std::map<std::string, int>& all() const { return known_; }

 private:
  std::map<std::string, int> known_;
};

// Steps back and forward over whole composites.
class History {
 public:
  void remember(const Composite& before);
  bool undo(Composite& now);
  bool redo(Composite& now);
  bool canUndo() const { return !back_.empty(); }
  bool canRedo() const { return !forward_.empty(); }
  void clear();

 private:
  std::vector<Composite> back_, forward_;
};

// The family a stop's name puts it in, and the footage it states ("8",
// "2 2/3", "IV" for the ranks of a mixture); empty when it states none.
std::string familyOf(const std::string& stopName);
std::string footageIn(const std::string& stopName);
// The name without its footage: "Principal 8'" -> "Principal".
std::string nameWithoutFootage(const std::string& stopName);
// What a drawstop is lettered with: no number of the source's own and no
// division, "2107_Fagot 32'" giving "Fagot 32'" and "GO  Ottava 4'" "Ottava 4'".
std::string stopLabel(const std::string& stopName);
// "VOIX HUMAINE" as "Voix humaine"; any other name as it is.
std::string evenName(const std::string& stopName);
// A name that says only where the stop stands, "P-1", "II-7" or "402"; `rest`
// gets what a bracket adds, "IV-14 (Plein Jeu)" giving "Plein Jeu".
bool isPlaceName(const std::string& stopName, std::string* rest = nullptr);
// A rank's name without its number, division and microphone position:
// "051. HO GO  Montre 16' (front)" and "Rear: GO: Montre 16'" give "Montre 16'".
std::string speakingRankName(const std::string& rankName);
double feet(const std::string& footage);   // 0 when it is no length
int privatePackageId(const std::string& name);
const char* roman(int n);

}  // namespace composite
