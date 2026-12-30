// Tremulants recorded as a second layer of the same pipe: the source crosses
// from the still layer to the moving one with sliders of its own, which its
// tremulant switch sets. Read by starting the source's own network, at rest
// and with each tremulant on.
#pragma once

#include "../source/SourceOrgan.h"

#include <memory>
#include <unordered_map>

namespace composite {

struct LayerSliders {
  struct At {
    int rest = 127, moving = 127;
    // The tremulant opens or closes it.
    bool still() const { return rest > moving; }
    bool recorded() const { return moving > rest; }
  };
  std::unordered_map<long long, At> of;  // by the source's ContinuousControl
  // Where the source starts each slider its layers follow, 0 to 127.
  std::unordered_map<long long, int> start;
  // What a layer loses to its slider as the organ opens; 0 for one that
  // starts shut, which a composite opens.
  double startDb(long long slider) const;
};

// Kept with the organ while it is open. Empty when no layer follows a slider.
std::shared_ptr<const LayerSliders> layerSliders(const SourceOrgan& organ);

}  // namespace composite
