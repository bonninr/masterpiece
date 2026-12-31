// Synthetic panels: stops the program sounds itself, added to an organ.
//
// A panel is a group of stops that plays from one keyboard of the organ, beside
// the stops that keyboard has. The player starts one from a preset -- the
// Hauptwerk of a baroque organ, a pedal's 32' and 16' -- or empty, and voices
// each rank in the sound editor. Every organ keeps its panels in a file of its
// own (<settings>/synth/<organ>.mpsynth); the sample set is never touched.
//
// addPanels() writes them into the organ's model as it opens: ranks, stops,
// their switches, and a console page a panel. From there on they are stops
// like any other: keys, couplers, pistons, MIDI, tuning, wind, swell boxes,
// tremulants, voicing, EQ and routing know no difference.
#pragma once

#include "StopTypes.h"
#include "SynthSource.h"

#include "../mp_core/OrganModel.h"

#include <juce_core/juce_core.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace mp::synth {

struct RankSpec {
  std::string type = "Principal";
  std::string feet = "8";
  std::string breaks;  // "48:2,60:2-2/3": the footage from each MIDI key on
  Voicing voicing;

  double feetAt(int key) const;
  bool operator==(const RankSpec&) const = default;
};

struct StopSpec {
  int id = 0;  // its own for good: pistons and MIDI know the stop by it
  std::string name;
  int from = 0;  // its lowest MIDI key, when it starts above the keyboard's; 0: the whole of it
  std::vector<RankSpec> ranks;
};

struct PanelSpec {
  int id = 0;
  std::string name;
  std::string style;  // of StopTypes::styleNames(); empty for none
  Id division = 0;
  std::string divisionName;  // finds the division again in another edition of the organ
  float levelDb = 0.0f;
  float reverb = 0.0f;  // how much of what is heard is the room: 0 to 1
  // The level of the organ's own stops there, heard in its samples: what
  // `levelDb` starts from.
  float organDb = 0.0f;
  std::vector<StopSpec> stops;
};

struct PanelSet {
  static constexpr int kMostStops = 4000;
  static constexpr int kMostRanks = 16;  // a stop

  std::vector<PanelSpec> panels;
  // The next ids. A number is not given twice while there are others left: a
  // piston saved with a stop that is gone does not draw a new one.
  int nextPanel = 1, nextStop = 1;
  // The church the pipes are heard in, the same for every panel: how long it
  // rings, and how little the two sides have in common, from 0 to 1.
  float reverbSeconds = 3.0f;
  float width = 0.5f;

  // A missing file is an organ with no panels. False for one that could not
  // be read; the set is then empty.
  bool read(const juce::File& file);
  bool write(const juce::File& file) const;
  juce::var toVar() const;
  bool fromVar(const juce::var& v);

  PanelSpec* find(int panelId);
  // A new panel from a preset or, with none, an empty one.
  PanelSpec& add(const struct PresetPanel* preset, const std::string& style, Id division, const std::string& divisionName);
  StopSpec& addStop(PanelSpec& panel, const StopSpec& like);
};

struct PresetPanel {
  std::string name;
  bool pedal = false;
  std::vector<StopSpec> stops;
};
struct PresetOrgan {
  std::string name, style;
  std::vector<PresetPanel> panels;
};
// The ones the program comes with.
const std::vector<PresetOrgan>& presets();

// A keyboard a panel can be given to: a division with keys of its own.
struct PanelKeyboard {
  Id division = 0;
  std::string name;
  bool pedal = false;
  int lowest = 36, highest = 96;  // MIDI
};
std::vector<PanelKeyboard> panelKeyboards(const OrganModel& model);

// Where a panel ended up in the organ.
struct Placed {
  Id division = 0;
  int lowest = 36, highest = 96;
};

// The ids of what a panel adds to the model, the same at every load.
Id switchIdOf(const StopSpec& stop);
Id stopIdOf(const StopSpec& stop);
Id rankIdOf(const StopSpec& stop, int rank);
Id pipeIdOf(const StopSpec& stop, int rank, int key);
bool isSynthetic(Id id);

// The pictures a panel's console page names, and their size on it.
inline std::string knobPictureName(bool reed, bool lit) {
  return std::string("synthetic-knob-") + (reed ? "reed" : "flue") + (lit ? "-on" : "-off");
}
inline constexpr int kKnobPx = 260;

// Writes the panels into a model just read, by panel id. A panel whose
// keyboard the organ does not have is left out, and stays in the set.
std::map<int, Placed> addPanels(const PanelSet& set, OrganModel& model);

// Their pipes, voiced for the source.
std::vector<VoicedRank> voicedRanks(const PanelSet& set, const std::map<int, Placed>& placed);
VoicedPipe voicedPipe(const PanelSpec& panel, const RankSpec& rank, int key);

}  // namespace mp::synth
