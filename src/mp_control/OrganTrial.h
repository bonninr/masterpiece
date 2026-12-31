// An organ started by itself, away from the one that plays, to ask it how it
// stands when it opens: what its controls are at, and which ranks a stop
// sounds. Sets that recorded a tremulant keep those takes silent with their
// wires and their sliders, and the definition says it nowhere else.
#pragma once

#include "EventNetwork.h"

#include "../mp_core/OrganModel.h"

#include <vector>

namespace mp {

class OrganTrial {
public:
  // The model has to stay while this is used.
  explicit OrganTrial(const OrganModel& model);

  // 0 to 127; -1 for a control the organ does not have.
  int value(Id control) const;

  // The ranks a stop sounds, each with the keys that play it and how far up
  // it they start: those it names, or those its keys open through the
  // pallets while it alone is drawn.
  std::vector<StopRankEntry> ranksOf(const Stop& stop);

private:
  const OrganModel& model_;
  EventNetwork net_;
};

}  // namespace mp
