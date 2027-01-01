#include "Layout.h"

#include "Naming.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace mp::editor::console {

namespace {

constexpr int kMargin = 12;     // page edge
constexpr int kBetween = 10;    // between blocks
constexpr int kPad = 8;         // block edge to its controls
constexpr int kTitle = 20;
constexpr int kPart = 14;       // between the parts of the middle
constexpr int kCheek = 14;      // beside the keyboards

constexpr const char* kColours[] = {"#8a8f98", "#3f7d4e", "#b08a2e", "#3a5f9a", "#7a4a8c", "#a23b36", "#5a8f8f"};

int gapOf(int size) { return size >= 60 ? 6 : size >= 36 ? 4 : 3; }
// Round knobs leave the corners of their squares free.
int gapOf(int size, const std::string& style) { return style != "round" ? gapOf(size) : size >= 56 ? 4 : 2; }

struct Grid {
  int cellW = 0, cellH = 0, gap = 0;
  int width(int columns) const { return columns * cellW + std::max(0, columns - 1) * gap; }
  int height(int rows) const { return rows * cellH + std::max(0, rows - 1) * gap; }
  int columnsIn(int w) const { return std::max(0, (w + gap) / (cellW + gap)); }
  Box at(int x, int y, int column, int row) const {
    return {x + column * (cellW + gap), y + row * (cellH + gap), cellW, cellH};
  }
};

int rowsFor(int count, int columns) { return columns > 0 ? (count + columns - 1) / columns : count > 0 ? 1 << 20 : 0; }

struct KeySet {
  int w, h;
};
constexpr KeySet kKeySets[] = {{20, 53}, {16, 43}, {12, 32}, {10, 28}, {8, 22}, {6, 16}};

bool isSharp(int note) {
  const int n = note % 12;
  return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

int naturalsIn(const Division& d) {
  int n = 0;
  for (int k = d.firstNote; k < d.firstNote + d.keys; ++k) n += isSharp(k) ? 0 : 1;
  return n;
}

// A pedalboard is spaced evenly but for the gaps with no sharp between.
int pedalUnits(const Division& d) {
  int units = 0;
  for (int k = d.firstNote; k < d.firstNote + d.keys; ++k)
    units += !isSharp(k) && k + 1 < d.firstNote + d.keys && !isSharp(k + 1) ? 2 : 1;
  return units;
}

// The manual whose stops stand with the pedal's: the one named as the main
// one, the surest name first, else the lowest.
const Division* mainManual(const Organ& c) {
  static const char* const kNames[] = {"hauptwerk", "grandorgue", "grand orgue", "grand-orgue", "hoofdwerk", "hovedv",
                                       "huvudverk", "grand'organo", "grand organo", "grande organo", "great"};
  const Division* lowest = nullptr;
  for (const Division& d : c.divisions)
    if (!d.pedal && !c.stopsOf(d.id).empty() && lowest == nullptr) lowest = &d;
  for (const char* name : kNames)
    for (const Division& d : c.divisions) {
      if (d.pedal || c.stopsOf(d.id).empty()) continue;
      std::string lower = d.name;
      std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char x) { return static_cast<char>(std::tolower(x)); });
      if (lower.find(name) != std::string::npos) return &d;
    }
  for (const Division& d : c.divisions)
    if (!d.pedal && (d.name == "HW" || d.name == "GO" || d.name == "G.O.") && !c.stopsOf(d.id).empty()) return &d;
  return lowest;
}

// The sizes a style is offered in, largest first.
std::vector<int> sizesOf(const std::string& style) {
  if (style == "round") return {65, 56, 48, 42, 36, 32, 28, 24};
  return {176, 160, 144, 128, 112, 96, 88, 80, 72, 65, 60, 54, 48, 42, 36};
}

}  // namespace

Organ Organ::make(const std::string& name, int manuals) {
  Organ o;
  o.name = name;
  for (int id = 1; id <= std::clamp(manuals, 1, kMostManuals) + 1; ++id) {
    Division d;
    d.id = id;
    d.pedal = id == 1;
    d.keys = d.pedal ? 32 : 61;
    d.colour = kColours[id - 1];
    o.divisions.push_back(d);
  }
  return o;
}

const Division* Organ::division(int id) const {
  const auto it = std::find_if(divisions.begin(), divisions.end(), [id](const Division& d) { return d.id == id; });
  return it != divisions.end() ? &*it : nullptr;
}

const Stop* Organ::stop(int id) const {
  const auto it = std::find_if(stops.begin(), stops.end(), [id](const Stop& s) { return s.id == id; });
  return it != stops.end() ? &*it : nullptr;
}

std::vector<const Stop*> Organ::stopsOf(int division) const {
  std::vector<const Stop*> out;
  for (const Stop& s : stops)
    if (s.division == division) out.push_back(&s);
  return out;
}

int Organ::manuals() const {
  return static_cast<int>(std::count_if(divisions.begin(), divisions.end(), [](const Division& d) { return !d.pedal; }));
}

std::vector<Coupler> Organ::couplers() const {
  std::vector<Coupler> out;
  const auto label = [](const Division& d) { return std::string(d.pedal ? "P" : roman(d.id - 1)); };
  for (const Division& from : divisions)
    for (const Division& to : divisions)
      if (from.id < to.id) out.push_back({from.id, to.id, label(to) + "/" + label(from)});
  return out;
}

Layout layOut(const Organ& c, const std::string& style) {
  using What = Control::What;
  Layout out;
  const Box page{0, 0, out.width, out.height};
  const int inner = out.width - 2 * kMargin;

  // --- the controls there are
  std::vector<Control> field;  // couplers and tremulants
  for (const Coupler& k : c.couplers()) {
    Control x;
    x.what = What::Coupler;
    x.ref = k.id();
    x.division = k.from;
    x.style = style;
    x.label = k.name;
    x.colour = c.division(k.from)->colour;
    field.push_back(x);
  }
  for (const Division& d : c.divisions)
    if (d.tremulant && !c.stopsOf(d.id).empty()) {
      Control x;
      x.what = What::Tremulant;
      x.ref = d.id;
      x.division = d.id;
      x.style = style;
      x.label = "Tremulant " + std::string(d.pedal ? "P" : roman(d.id - 1));
      x.colour = d.colour;
      field.push_back(x);
    }

  std::vector<Control> pistons;
  const auto piston = [&](What what, int ref, const std::string& label) {
    Control x;
    x.what = what;
    x.ref = ref;
    x.style = "piston";
    x.label = label;
    pistons.push_back(x);
  };
  piston(What::Set, 1, "Set");
  piston(What::Cancel, 1, "GC");
  const size_t others = pistons.size();
  for (int g = 1; g <= c.generals; ++g) piston(What::General, g, std::to_string(g));

  std::vector<Control> shoes;
  for (const Division& d : c.divisions) {
    if (!d.enclosed || c.stopsOf(d.id).empty()) continue;
    Control x;
    x.what = What::Shoe;
    x.ref = d.id;
    x.style = "shoe";
    x.label = d.name;
    x.colour = d.colour;
    shoes.push_back(x);
  }

  // --- the middle of the console: the desk, the manuals, the pistons,
  // the shoes and the pedalboard, one under the other
  std::vector<const Division*> manuals;
  const Division* pedal = nullptr;
  for (const Division& d : c.divisions) {
    if (d.pedal) pedal = &d;
    else manuals.push_back(&d);
  }
  const int tall = out.height - 2 * kMargin;
  constexpr int kRail = 6;  // under a keyboard

  struct Middle {
    KeySet keys{};
    int width = 0, manualsH = 0, pistonsH = 0, shoesH = 0, pedalH = 0;
    int pistonSize = 0, pedalUnit = 0, pedalKey = 0, perRow = 10, shoeW = 0, shoeH = 0, shoeCell = 0, shoesWide = 1;
    int parts() const { return (manualsH > 0) + (pistonsH > 0) + (shoesH > 0) + (pedalH > 0); }
    int height() const { return manualsH + pistonsH + shoesH + pedalH + std::max(0, parts() - 1) * kPart + 2 * kPad; }
  };
  const auto middleOf = [&](const KeySet& k) {
    Middle m;
    m.keys = k;
    m.pistonSize = k.w >= 16 ? 30 : 22;
    int wide = 0;
    for (const Division* d : manuals) wide = std::max(wide, naturalsIn(*d) * k.w);
    m.manualsH = static_cast<int>(manuals.size()) * (k.h + kRail);
    if (pedal != nullptr) {
      const int units = std::max(1, pedalUnits(*pedal));
      // Nearly as wide as the manuals, and long as a pedal is.
      m.pedalUnit = std::max(4, std::min(k.w, wide * 9 / 10 / units));
      m.pedalKey = std::max(k.h + 8, m.pedalUnit * 6);
      m.pedalH = m.pedalKey + kRail;
      wide = std::max(wide, units * m.pedalUnit);
    }
    m.shoeW = k.w >= 16 ? 60 : k.w >= 10 ? 46 : 34;
    m.shoeH = m.shoeW * 61 / 46;
    m.shoeCell = m.shoeH + 16;
    if (!pistons.empty()) wide = std::max(wide, 10 * (m.pistonSize + 4) - 4);
    if (!shoes.empty()) wide = std::max(wide, std::min(4, static_cast<int>(shoes.size())) * (m.shoeW + 18));
    if (!pistons.empty()) {
      const int step = m.pistonSize + 4, left = static_cast<int>(pistons.size() - others);
      while (m.perRow < 40 && (m.perRow + 10) * step + m.perRow / 10 * 8 <= wide && m.perRow < left) m.perRow += 10;
      m.pistonsH = (rowsFor(static_cast<int>(others), std::max(1, (wide + 4) / step)) + rowsFor(left, m.perRow)) * step;
    }
    if (!shoes.empty()) {
      m.shoesWide = std::max(1, wide / (m.shoeW + 18));
      m.shoesH = rowsFor(static_cast<int>(shoes.size()), m.shoesWide) * m.shoeCell;
    }
    m.width = wide + 2 * kPad + 2 * kCheek;
    return m;
  };
  // The largest keys that leave each jamb nearly a third of the page.
  Middle middle = middleOf(kKeySets[5]);
  for (const KeySet& k : kKeySets) {
    const Middle m = middleOf(k);
    if (m.width > inner * 37 / 100 || m.height() > tall * 9 / 10) continue;
    middle = m;
    break;
  }

  // --- the jambs: the pedal and the main manual at the left, the others at
  // the right; each has its own couplers and tremulants under its stops
  struct Jamb {
    std::vector<const Division*> divisions;
    std::vector<Control> field;
    Box box;
  };
  Jamb jambs[2];
  const Division* main = mainManual(c);
  std::vector<const Division*> played;
  for (const Division* d : manuals)
    if (!c.stopsOf(d->id).empty()) played.push_back(d);
  const bool pedalStops = pedal != nullptr && !c.stopsOf(pedal->id).empty();
  // A lone manual stands across from its pedal.
  const bool lone = played.size() == 1 && pedalStops;
  const auto sideOf = [&](int division) {
    if (pedal != nullptr && division == pedal->id) return 0;
    return main != nullptr && division == main->id && !lone ? 0 : 1;
  };
  if (pedalStops) jambs[sideOf(pedal->id)].divisions.push_back(pedal);
  for (const Division* d : played) jambs[sideOf(d->id)].divisions.push_back(d);
  for (Control& k : field) jambs[sideOf(k.division)].field.push_back(k);
  const int jambW = (inner - middle.width - 2 * kBetween) / 2;
  jambs[0].box = {kMargin, kMargin, jambW, tall};
  jambs[1].box = {out.width - kMargin - jambW, kMargin, jambW, tall};

  struct Fitted {
    Grid stops, couplers;
    std::vector<int> columns, rows;  // per division
    int couplerColumns = 1, couplerH = 0, used = 0;
    int leftOut = 0;
  };
  const auto fit = [&](const Jamb& j, int stopSize, int couplerSize) {
    Fitted f;
    f.stops = {stopSize, stopSize, gapOf(stopSize, style)};
    f.couplers = {couplerSize, couplerSize, gapOf(couplerSize, style)};
    const int wide = jambW - 2 * kPad;
    const int most = f.stops.columnsIn(wide), couplersMost = f.couplers.columnsIn(wide);
    const int blocks = static_cast<int>(j.divisions.size()) + (j.field.empty() ? 0 : 1);
    if ((most == 0 && !j.divisions.empty()) || (couplersMost == 0 && !j.field.empty())) {
      f.leftOut = 1 << 20;
      return f;
    }
    f.couplerColumns = std::max(1, std::min(couplersMost, static_cast<int>(j.field.size())));
    // Two rows of few read better than one and a half.
    const int couplerRows = j.field.empty() ? 0 : rowsFor(static_cast<int>(j.field.size()), f.couplerColumns);
    if (couplerRows > 1) f.couplerColumns = rowsFor(static_cast<int>(j.field.size()), couplerRows);
    f.couplerH = j.field.empty() ? 0 : f.couplers.height(couplerRows) + 2 * kPad;
    // As few columns as the height allows, so the jamb fills from top to bottom.
    for (int columns = std::min(most, 3); columns <= most; ++columns) {
      f.columns.clear();
      f.rows.clear();
      f.used = f.couplerH + std::max(0, blocks - 1) * kBetween;
      for (const Division* d : j.divisions) {
        const int count = static_cast<int>(c.stopsOf(d->id).size());
        f.columns.push_back(columns);
        f.rows.push_back(rowsFor(count, columns));
        f.used += f.stops.height(f.rows.back()) + kTitle + 2 * kPad;
      }
      if (f.used <= tall) return f;
    }
    // Too many: rows go from the longest division until the rest fits.
    while (f.used > tall) {
      size_t longest = 0;
      for (size_t i = 1; i < f.rows.size(); ++i)
        if (f.rows[i] > f.rows[longest]) longest = i;
      if (f.rows.empty() || f.rows[longest] <= 0) break;
      --f.rows[longest];
      f.used -= f.stops.cellH + f.stops.gap;
    }
    for (size_t i = 0; i < f.rows.size(); ++i)
      f.leftOut += std::max(0, static_cast<int>(c.stopsOf(j.divisions[i]->id).size()) - f.rows[i] * f.columns[i]);
    if (f.used > tall) f.leftOut += static_cast<int>(j.field.size()) + 1;
    return f;
  };

  const std::vector<int> stopSizes = sizesOf(style);
  // The room goes to the stops first.
  std::vector<int> couplerSizes = stopSizes;
  std::erase_if(couplerSizes, [](int z) { return z > 96; });
  // The largest sizes that fit, the same in both jambs.
  Fitted best[2];
  int bestLeft = -1;
  for (size_t sum = 0; sum < stopSizes.size() + couplerSizes.size() - 1 && bestLeft != 0; ++sum)
    for (size_t z = 0; z < stopSizes.size() && bestLeft != 0; ++z) {
      if (sum < z || sum - z >= couplerSizes.size()) continue;
      // Couplers never larger than the stops.
      if (couplerSizes[sum - z] > stopSizes[z] && sum - z + 1 < couplerSizes.size()) continue;
      Fitted a = fit(jambs[0], stopSizes[z], couplerSizes[sum - z]), b = fit(jambs[1], stopSizes[z], couplerSizes[sum - z]);
      const int left = a.leftOut + b.leftOut;
      if (bestLeft < 0 || left < bestLeft) best[0] = std::move(a), best[1] = std::move(b), bestLeft = left;
    }
  out.stopSize = best[0].stops.cellW;

  const auto place = [&](Control x, const Box& box, const Box& room) {
    x.box = box;
    if (!box.inside(room) || !box.inside(page)) {
      ++out.leftOut;
      return false;
    }
    out.controls.push_back(std::move(x));
    return true;
  };

  for (int side = 0; side < 2; ++side) {
    const Jamb& j = jambs[side];
    const Fitted& f = best[side];
    if (j.divisions.empty() && j.field.empty()) {
      out.blocks.push_back({"", j.box, 0});
      continue;
    }
    if (f.columns.size() != j.divisions.size()) {
      for (const Division* d : j.divisions) out.leftOut += static_cast<int>(c.stopsOf(d->id).size());
      out.leftOut += static_cast<int>(j.field.size());
      continue;
    }
    // Spare height goes to the divisions by their rows, and in them between
    // the rows; spare width between the columns.
    const int spare = std::max(0, tall - f.used);
    int allRows = 0, rowsBefore = 0;
    for (const int n : f.rows) allRows += n;
    int y = j.box.y;
    for (size_t i = 0; i < j.divisions.size(); ++i) {
      const Division& d = *j.divisions[i];
      const int columns = f.columns[i], rows = f.rows[i];
      const int share = spare * (rowsBefore + rows) / std::max(1, allRows) - spare * rowsBefore / std::max(1, allRows);
      rowsBefore += rows;
      const Box box{j.box.x, y, j.box.w, f.stops.height(rows) + kTitle + 2 * kPad + share};
      out.blocks.push_back({d.name, box, kTitle});
      const int gapX = f.stops.gap + std::min(f.stops.cellW * 2 / 5, (box.w - 2 * kPad - f.stops.width(columns)) / (columns + 1));
      const int gapY = f.stops.gap + std::min(f.stops.cellH * 2 / 5, share / (rows + 1));
      const int stepX = f.stops.cellW + gapX, stepY = f.stops.cellH + gapY;
      const int gridW = columns * stepX - gapX, gridH = rows * stepY - gapY;
      const int left = box.x + (box.w - gridW) / 2;
      const int top = box.y + kTitle + kPad + (box.h - kTitle - 2 * kPad - gridH) / 2;
      int next = 0;
      for (const Stop* one : c.stopsOf(d.id)) {
        const int column = next % columns, row = next / columns;
        ++next;
        Control k;
        k.what = What::Stop;
        k.ref = one->id;
        k.division = d.id;
        k.style = style;
        k.label = one->footage.empty() ? one->name : nameWithoutFootage(one->name);
        // One named by two lengths says them itself.
        k.footage = k.label == one->name && one->name.find(" + ") != std::string::npos ? std::string() : one->footage;
        k.reed = one->family == "reed";
        k.colour = d.colour;
        place(std::move(k), {left + column * stepX, top + row * stepY, f.stops.cellW, f.stops.cellH}, box);
      }
      y += box.h + kBetween;
    }
    if (!j.field.empty()) {
      // With no stops over them, the couplers' panel is the whole jamb.
      // Never over a division: what then has no room is counted.
      const int from = std::max(j.box.bottom() - f.couplerH, y);
      const Box band = j.divisions.empty() ? j.box : Box{j.box.x, from, j.box.w, std::max(0, j.box.bottom() - from)};
      out.blocks.push_back({"", band, 0});
      const int gridW = f.couplers.width(f.couplerColumns), left = band.x + (band.w - gridW) / 2;
      for (size_t i = 0; i < j.field.size(); ++i)
        place(j.field[i],
              f.couplers.at(left, band.y + kPad, static_cast<int>(i) % f.couplerColumns, static_cast<int>(i) / f.couplerColumns), band);
    }
  }

  // --- the middle, from the pedalboard up
  const Box deck{kMargin + jambW + kBetween, kMargin, inner - 2 * jambW - 2 * kBetween, tall};
  out.blocks.push_back({"", deck, 0});
  const int spare = std::max(0, tall - middle.height());
  // What is over: most of it to the desk, some between the parts.
  const int air = middle.parts() > 1 ? std::min(60, spare / 4 / (middle.parts() - 1)) : 0;
  const int over = spare - air * std::max(0, middle.parts() - 1);
  if (over >= 90) out.desk = {deck.x + kPad + 8, deck.y + kPad + 8, deck.w - 2 * kPad - 16, std::min(over - 24, deck.w * 3 / 5)};
  int y = deck.y + kPad + (out.desk.h > 0 ? over - (over - out.desk.h - 8) / 2 : over / 2);

  const int pistonSize = middle.pistonSize, step = pistonSize + 4;
  const KeySet keySet = middle.keys;
  // The highest manual first.
  for (size_t i = manuals.size(); i-- > 0;) {
    const Division& d = *manuals[i];
    int x = deck.x + (deck.w - naturalsIn(d) * keySet.w) / 2;
    const int last = d.firstNote + d.keys - 1;
    for (int note = d.firstNote; note <= last; ++note) {
      ConsoleKey k;
      k.division = d.id;
      k.note = note;
      if (isSharp(note)) {
        k.shape = "Sharp";
        const int w = std::max(3, keySet.w / 2);
        k.box = {x - w / 2, y, w, keySet.h * 19 / 32};
      } else {
        const bool before = note > d.firstNote && isSharp(note - 1), after = note < last && isSharp(note + 1);
        k.shape = before && after ? "D" : after ? "C" : before ? "E" : "Natural";
        k.box = {x, y, keySet.w, keySet.h};
        x += keySet.w;
      }
      out.keys.push_back(k);
    }
    y += keySet.h + kRail;
  }
  y += kPart + air;
  if (!pistons.empty()) {
    const int across = std::max(1, (deck.w - 2 * kPad + 4) / step);
    const auto row = [&](size_t from, size_t to, int perRow, bool tens) {
      for (size_t i = from; i < to; ++i) {
        const int n = static_cast<int>(i - from), column = n % perRow;
        const int here = std::min(perRow, static_cast<int>(to - from));
        const int wide = here * step - 4 + (tens ? (here - 1) / 10 * 8 : 0);
        place(pistons[i], {deck.x + (deck.w - wide) / 2 + column * step + (tens ? column / 10 * 8 : 0), y + n / perRow * step, pistonSize, pistonSize}, deck);
      }
      y += rowsFor(static_cast<int>(to - from), perRow) * step;
    };
    row(0, others, across, false);
    row(others, pistons.size(), middle.perRow, true);
    y += kPart + air;
  }
  if (!shoes.empty()) {
    const int cell = middle.shoeW + 18, count = static_cast<int>(shoes.size());
    for (int i = 0; i < count; ++i) {
      const int row = i / middle.shoesWide, here = std::min(middle.shoesWide, count - row * middle.shoesWide);
      place(shoes[static_cast<size_t>(i)],
            {deck.x + (deck.w - here * cell + 18) / 2 + i % middle.shoesWide * cell, y + row * middle.shoeCell, middle.shoeW, middle.shoeH}, deck);
    }
    y += middle.shoesH + kPart + air;
  }
  if (pedal != nullptr) {
    const int unit = middle.pedalUnit, h = middle.pedalKey;
    int x = deck.x + (deck.w - pedalUnits(*pedal) * unit) / 2;
    const int last = pedal->firstNote + pedal->keys - 1;
    y += kRail;
    for (int note = pedal->firstNote; note <= last; ++note) {
      ConsoleKey k;
      k.division = pedal->id;
      k.note = note;
      k.pedal = true;
      const bool sharp = isSharp(note);
      k.shape = sharp ? "Sharp" : "Natural";
      k.box = {x, y, unit, sharp ? h * 18 / 40 : h};
      x += !sharp && note < last && !isSharp(note + 1) ? 2 * unit : unit;
      out.keys.push_back(k);
    }
  }
  return out;
}

std::string fittingStyle(const Organ& c) {
  const Layout l = layOut(c, "ivory");
  return l.leftOut == 0 && l.stopSize >= 65 ? "ivory" : "round";
}

}  // namespace mp::editor::console
