// What a division gives the pipes that are added to it: its compass, and the
// rank their wind, their swell boxes and their tremulant are taken from.
#pragma once

#include "OrganModel.h"

#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mp {

struct DivisionGround {
  bool keyed = false;
  bool noises = false;  // it has stops, and every one is a noise or an effect
  int lowest = 127, highest = 0;
  const Rank* rank = nullptr;

  bool plays() const { return keyed && highest >= lowest; }
  const Pipe* nearest(int key) const;
};

// An organ may name no rank in its stops: a key closes the switch of a note of
// the division, and that switch and the stop's own open the pipe's pallet
// together, over several others. This follows the wires.
class OrganWiring {
public:
  explicit OrganWiring(const OrganModel& model) : model_(model) {}

  // The ranks with a pallet that both the keys of a division and one of its
  // stops lead to.
  std::set<Id> ranksOf(Id division);

  // The ranks one stop reaches that way, each with the keys that play it and
  // how far up it they start. Empty for a stop that names its ranks.
  std::vector<StopRankEntry> ranksOfStop(const Stop& stop);

  // The wires from a stop's switch towards the pallets it opens, as places in
  // the model's list of linkages: without them the switch opens none.
  std::vector<size_t> wiresToPallets(Id stopSwitch);

  DivisionGround groundOf(Id division);

private:
  void read();
  // Every switch down the wires from these. A stop is not followed through a
  // key: what a key moves is the key's.
  std::unordered_set<Id> ledTo(std::vector<Id> from, bool stopAtKeys) const;

  struct Pallet {
    Id rank = 0;
    int note = 0;
  };
  const OrganModel& model_;
  bool read_ = false;
  std::unordered_map<Id, std::vector<Id>> next_;
  std::unordered_set<Id> keys_;
  std::unordered_map<Id, std::vector<Pallet>> pallets_;  // by their switch
};

// `pipe` stands beside `like`: on its chest, in its boxes, under its
// tremulant. It takes as much more air as it is longer.
void standBeside(const Pipe& like, Pipe& pipe, OrganModel& model);

}  // namespace mp
