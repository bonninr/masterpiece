// Where everything stands on the console's one page, as on an organ: in the
// middle the desk, the manuals, the shoes and the pedalboard; at the left the
// jamb of the pedal and the main manual, at the right that of the others,
// each with its couplers and tremulants under its stops.
// The size of the controls is the largest that fits, or the player's own;
// what then does not fit is counted, never drawn over another control.
#pragma once

#include "../blend/Composite.h"

#include <string>
#include <vector>

namespace composite {

struct Box {
  int x = 0, y = 0, w = 0, h = 0;
  int right() const { return x + w; }
  int bottom() const { return y + h; }
  bool overlaps(const Box& o) const { return x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom(); }
  bool inside(const Box& o) const { return x >= o.x && y >= o.y && right() <= o.right() && bottom() <= o.bottom(); }
};

struct Control {
  enum class What {
    Stop, Coupler, Tremulant, General, Divisional, Cancel, Set, Previous, Next, Reversible, Tutti, Shoe
  };
  What what = What::Stop;
  int ref = 0;        // the stop's, coupler's, division's or piston's number; a shoe's: below
  int division = 0;   // whose it is; 0 for the whole organ
  Box box;
  std::string style;  // ivory, ringed, round, tab, tablet, piston, shoe
  std::string label;  // without the footage
  std::string footage;
  std::string colour; // of its ring or tint
  bool reed = false;
  // Which fifth of the page it is in, across and down: a knob is seen from there.
  int viewX = 2, viewY = 1;
};
// A Shoe's ref: the division's number, or one of these; a perspective
// slider's is kPerspectiveShoe + its place in Console::perspectives.
constexpr int kGeneralSwellShoe = 20;
constexpr int kCrescendoShoe = 21;
constexpr int kPerspectiveShoe = 100;

struct ConsoleKey {
  int division = 0;
  int note = 60;
  bool pedal = false;
  std::string shape;  // C, D, E, Natural, Sharp
  Box box;
};

struct Block {
  std::string title;
  std::string colour;
  Box box;        // the panel, its title strip included
  int titleHeight = 0;
};

struct Perspective {
  int source = 0;
  std::string name;
};

struct ConsoleLayout {
  int width = 0, height = 0;
  std::string style;       // of the stops
  int stopWidth = 0, stopHeight = 0;
  int couplerWidth = 0, couplerHeight = 0;
  int pistonSize = 0;
  int naturalWidth = 0, naturalHeight = 0;
  std::vector<Control> controls;
  std::vector<ConsoleKey> keys;
  std::vector<Block> blocks;
  Box desk;                // the music desk over the manuals; empty with no room for one
  std::string deskTitle;   // the plate on it
  std::vector<Perspective> perspectives;
  int leftOut = 0;         // controls the page has no room for
};

// `perspectives`: the level sliders wanted, a source's microphone positions.
ConsoleLayout layOut(const Composite& c, const std::vector<Perspective>& perspectives = {});

// The sizes a style is offered in, largest first.
std::vector<std::pair<int, int>> controlSizes(const std::string& style);

// The style this many stops look best in on this page: the carved knobs while
// all of them have room at a size that shows them, else the round ones.
std::string fittingStyle(const Composite& c, const std::vector<Perspective>& perspectives = {});

}  // namespace composite
