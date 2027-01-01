// The stops there are to choose from: the organ's own, those the program
// sounds by itself, and those of the other organs installed here.
#pragma once

#include "EditSession.h"

#include <string>
#include <vector>

namespace mp {
struct ReadyPanel;
}

namespace mp::editor {

struct OfferedStop {
  std::string name, division;
  std::string family;   // "principal", "flute", "string", "reed", "mixture" or "other"
  std::string footage;  // "8", "2-2/3"; empty for none
  std::vector<NewStop::Part> ranks;
  std::string letters;  // its names, for the search
};

// What one organ has to offer.
struct Shelf {
  enum class Kind { Own, Ready, Installed };
  Kind kind = Kind::Own;
  std::string name;
  std::string file;
  Id organId = 0;
  std::string why;       // nothing can be taken from it, and this is the reason
  bool reading = false;  // its stops are not known yet
  std::vector<OfferedStop> stops;
};

struct Wanted {
  std::string words;  // each stands in one of the names
  std::string family, footage;
  int shelf = -1;     // all of them
};

struct Pick {
  int shelf = 0, stop = 0;
  auto operator<=>(const Pick&) const = default;
};

// Those that bear the words in their own name come first.
std::vector<Pick> matching(const std::vector<Shelf>& shelves, const Wanted& wanted);
std::vector<std::string> footagesIn(const std::vector<Shelf>& shelves);

// A stop with its family, its footage and its letters worked out.
OfferedStop offered(std::string name, std::string division, std::vector<NewStop::Part> ranks, const std::vector<std::string>& rankNames = {});
Shelf ownShelf(const EditSession& session);
// One for each kind of organ.
std::vector<Shelf> readyShelves(const std::vector<ReadyPanel>& panels);

}  // namespace mp::editor
