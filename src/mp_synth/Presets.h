// The stops the program comes with: the divisions of thirteen organs, and a few
// for a small one. data/divisions.json holds them.
#pragma once

#include "StopTypes.h"

#include <string>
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

struct PresetStop {
  std::string name;
  int from = 0;  // its lowest MIDI key, when it starts above the keyboard's; 0: the whole of it
  std::vector<RankSpec> ranks;
};
struct PresetPanel {
  std::string name;
  bool pedal = false;
  std::vector<PresetStop> stops;
};
struct PresetOrgan {
  std::string name, style;
  std::vector<PresetPanel> panels;
};
const std::vector<PresetOrgan>& presets();

}  // namespace mp::synth
