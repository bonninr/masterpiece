// Finding stops over all the open organs: by name, keys, family, footage,
// microphone position, and what the composite does not play yet.
#pragma once

#include "Composite.h"

namespace composite {

struct Filter {
  enum class Keys { Any, Pedal, Manuals };
  // Each word stands in the stop's, its division's, its organ's or one of its
  // ranks' names; case and accents make no difference.
  std::string words;
  std::set<int> sources;     // empty for all
  Keys keys = Keys::Any;
  std::string family;        // as familyOf gives it
  std::string footage;       // "8"; "mixture" for those without one
  std::string position;      // recorded from there
  bool recordedTremulant = false;
  bool enclosed = false;
  bool unused = false;       // no stop of the composite plays it
  bool operator==(const Filter&) const = default;
  bool empty() const { return *this == Filter{}; }
};

struct Found {
  int source = 0;
  long long division = 0;  // 0 with a rank that no stop draws
  long long stop = 0;      // 0 the same
  std::vector<long long> ranks;
};
// In the order of the organs, their divisions and stops; ranks without a stop
// at each organ's end.
std::vector<Found> matching(const Composite& c, const SourceShelf& shelf, const Filter& filter);

// What there is to choose from.
std::vector<std::string> footagesIn(const SourceShelf& shelf);
std::vector<std::string> positionsIn(const SourceShelf& shelf);

// Small letters without accents: "Flûte" gives "flute".
std::string plainLetters(const std::string& text);

}  // namespace composite
