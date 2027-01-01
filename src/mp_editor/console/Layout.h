// Where everything stands on a new organ's one page: in the middle the desk,
// the manuals, the pistons, the shoes and the pedalboard; at the left the jamb
// of the pedal and the main manual, at the right that of the others, each with
// its couplers and tremulants under its stops.
// The size of the knobs is the largest that fits; what then does not fit is
// counted, never drawn over another control.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace mp::editor::console {

struct Stop {
  int id = 0;
  int division = 0;
  std::string name;
  std::string family;   // principal, flute, string, reed, mixture, other
  std::string footage;  // "8", "2 2/3"; empty when it states none
};

struct Division {
  int id = 0;  // 1 the pedal, 2 the first manual, 3 the second ...
  std::string name;
  bool pedal = false;
  int firstNote = 36, keys = 61;
  bool enclosed = false;
  bool tremulant = true;
  std::string colour;  // "#rrggbb"
};

struct Coupler {
  int from = 0;  // the division whose keys are played
  int to = 0;    // the division that sounds
  std::string name;
  int id() const { return from * 10 + to; }
};

// What the page is laid out for.
struct Organ {
  static constexpr int kMostManuals = 6;
  std::string name;
  std::vector<Division> divisions;
  std::vector<Stop> stops;  // in console order within each division
  int generals = 10;

  // A pedal and `manuals` manuals, each with its colour.
  static Organ make(const std::string& name, int manuals);
  const Division* division(int id) const;
  const Stop* stop(int id) const;
  std::vector<const Stop*> stopsOf(int division) const;
  int manuals() const;
  // Each manual to those under it, and all to the pedal.
  std::vector<Coupler> couplers() const;
};

struct Box {
  int x = 0, y = 0, w = 0, h = 0;
  int right() const { return x + w; }
  int bottom() const { return y + h; }
  bool overlaps(const Box& o) const { return x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom(); }
  bool inside(const Box& o) const { return x >= o.x && y >= o.y && right() <= o.right() && bottom() <= o.bottom(); }
};

struct Control {
  enum class What { Stop, Coupler, Tremulant, General, Cancel, Set, Shoe };
  What what = What::Stop;
  int ref = 0;       // the stop's, coupler's, division's or piston's number
  int division = 0;  // whose it is; 0 for the whole organ
  Box box;
  std::string style;  // ivory, ringed, round, tab, tablet, piston, shoe
  std::string label;  // without the footage
  std::string footage;
  std::string colour;  // of its ring or tint
  bool reed = false;
};

struct ConsoleKey {
  int division = 0;
  int note = 60;
  bool pedal = false;
  std::string shape;  // C, D, E, Natural, Sharp
  Box box;
};

struct Block {
  std::string title;
  Box box;  // the panel, its title strip included
  int titleHeight = 0;
};

struct Layout {
  int width = 1920, height = 1080;
  int stopSize = 0;
  std::vector<Control> controls;
  std::vector<ConsoleKey> keys;
  std::vector<Block> blocks;
  Box desk;         // the music desk over the manuals; empty with no room for one
  int leftOut = 0;  // controls the page has no room for
};

// `style`: ivory or round, of the stops, the couplers and the tremulants.
Layout layOut(const Organ& organ, const std::string& style);

// The style this many stops look best in: the carved knobs while all of them
// have room at a size that shows them, else the round ones.
std::string fittingStyle(const Organ& organ);

}  // namespace mp::editor::console
