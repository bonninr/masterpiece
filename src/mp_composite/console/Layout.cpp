#include "Layout.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>

namespace composite {

namespace {

constexpr int kMargin = 12;     // page edge
constexpr int kBetween = 10;    // between blocks
constexpr int kPad = 8;         // block edge to its controls
constexpr int kTitle = 20;
constexpr int kPart = 14;       // between the parts of the middle
constexpr int kCheek = 14;      // beside the keyboards

// Dark turned wood.
constexpr const char* kWoodRing = "#4a2c1c";

int gapOf(int size) { return size >= 60 ? 6 : size >= 36 ? 4 : 3; }
// Round knobs leave the corners of their squares free.
int gapOf(int size, const std::string& style) { return style != "round" ? gapOf(size) : size >= 56 ? 4 : 2; }

struct Grid {
  int cellW = 0, cellH = 0, gap = 0;
  int width(int columns) const { return columns * cellW + std::max(0, columns - 1) * gap; }
  int height(int rows) const { return rows * cellH + std::max(0, rows - 1) * gap; }
  int columnsIn(int w) const { return std::max(0, (w + gap) / (cellW + gap)); }
  int rowsIn(int h) const { return std::max(0, (h + gap) / (cellH + gap)); }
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

int familyRank(const std::string& family) {
  static const char* const kOrder[] = {"principal", "flute", "string", "other", "mixture", "reed"};
  for (int i = 0; i < 6; ++i)
    if (family == kOrder[i]) return i;
  return 3;
}

std::string familyColour(const std::string& family) {
  static const std::map<std::string, std::string> list = {{"principal", "#4a6fa5"}, {"flute", "#4f8a5b"},
                                                          {"string", "#b08a2e"},    {"reed", "#a23b36"},
                                                          {"mixture", "#7a4a8c"},   {"other", "#8a8f98"}};
  const auto it = list.find(family);
  return it != list.end() ? it->second : "#8a8f98";
}

std::vector<const Stop*> ordered(const Composite& c, int division) {
  std::vector<const Stop*> stops = c.stopsOf(division);
  if (c.console.order == "pitch")
    std::stable_sort(stops.begin(), stops.end(), [](const Stop* a, const Stop* b) {
      const auto key = [](const Stop* s) {
        // Flues by length, then mixtures, then reeds by length.
        const int group = s->family == "reed" ? 2 : s->family == "mixture" ? 1 : 0;
        return std::make_tuple(group, -feet(s->footage), familyRank(s->family));
      };
      return key(a) < key(b);
    });
  return stops;
}

// The manual whose stops stand with the pedal's: the one named as the main
// one, the surest name first, else the lowest.
const Division* mainManual(const Composite& c) {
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

}  // namespace

std::vector<std::pair<int, int>> controlSizes(const std::string& style) {
  if (style == "ivory" || style == "ringed") 
    return {{176, 176}, {160, 160}, {144, 144}, {128, 128}, {112, 112}, {96, 96}, {88, 88}, {80, 80},
            {72, 72},   {65, 65},   {60, 60},   {54, 54},   {48, 48},   {42, 42}, {36, 36}};
  if (style == "round") return {{65, 65}, {56, 56}, {48, 48}, {42, 42}, {36, 36}, {32, 32}, {28, 28}, {24, 24}};
  if (style == "tablet") return {{96, 58}, {84, 51}, {72, 44}, {54, 34}, {40, 26}};
  if (style == "piston") return {{40, 40}, {30, 30}, {22, 22}};
  if (style == "stock") return {{65, 65}};
  return {{144, 144}, {128, 128}, {112, 112}, {96, 96}, {80, 80}, {64, 64}, {48, 48}, {36, 36}, {28, 28}, {22, 22}};
}

ConsoleLayout layOut(const Composite& c, const std::vector<Perspective>& perspectives) {
  using What = Control::What;
  ConsoleLayout out;
  out.width = c.console.width;
  out.height = c.console.height;
  out.style = c.console.style;
  out.perspectives = perspectives;
  out.deskTitle = c.name;
  const Box page{0, 0, out.width, out.height};
  const int inner = out.width - 2 * kMargin;
  const bool stock = c.console.style == "stock";

  // --- the controls there are
  std::vector<Control> field;  // couplers and tremulants
  const std::string couplerStyle = stock || c.console.couplers == "stock" ? "stock" : c.console.couplers;
  for (const Coupler& k : c.couplers()) {
    if (!k.on) continue;
    Control x;
    x.what = What::Coupler;
    x.ref = k.id();
    x.division = k.from;
    x.style = couplerStyle;
    const size_t space = k.name.rfind(' ');
    const bool pitch = k.kind == Coupler::Kind::Plain && space != std::string::npos;
    x.label = pitch ? k.name.substr(0, space) : k.name;
    x.footage = pitch ? k.name.substr(space + 1) : std::string();
    x.colour = c.division(k.from)->colour;
    field.push_back(x);
  }
  for (const Division& d : c.divisions)
    if (d.tremulant && !c.stopsOf(d.id).empty()) {
      Control x;
      x.what = What::Tremulant;
      x.ref = d.id;
      x.division = d.id;
      x.style = couplerStyle;
      x.label = "Tremulant " + std::string(d.pedal ? "P" : roman(d.id - 1));
      x.colour = d.colour;
      field.push_back(x);
    }
  if (c.generalTremulant && std::any_of(c.divisions.begin(), c.divisions.end(), [&](const Division& d) {
        return d.tremulant && !c.stopsOf(d.id).empty();
      })) {
    Control x;
    x.what = What::Tremulant;
    x.style = couplerStyle;
    x.label = "Tremulant";
    x.colour = "#8a8f98";
    field.push_back(x);
  }

  std::vector<Control> pistons;
  const auto piston = [&](What what, int ref, const char* label, int division = 0) {
    Control x;
    x.what = what;
    x.ref = ref;
    x.division = division;
    x.style = stock ? "stock-piston" : "piston";
    x.label = label;
    pistons.push_back(x);
  };
  if (c.pistons.drawn) {
    if (c.pistons.set) piston(What::Set, 1, "Set");
    if (c.pistons.cancel) piston(What::Cancel, 1, "GC");
    if (c.pistons.sequencer) piston(What::Previous, 1, "<"), piston(What::Next, 1, ">");
    if (c.pistons.tutti) piston(What::Tutti, 1, "T");
    if (c.pistons.reversibles)
      for (const Division& d : c.divisions) {
        if (d.pedal) continue;
        // Its coupler to the pedal at the unison, when that one is drawn.
        const Coupler to{Coupler::Kind::Plain, 1, d.id, 0, false, {}};
        if (std::any_of(field.begin(), field.end(), [&](const Control& k) { return k.what == What::Coupler && k.ref == to.id(); }))
          piston(What::Reversible, d.id, (std::string(roman(d.id - 1)) + "/P").c_str(), d.id);
      }
  }
  const size_t others = pistons.size();
  for (int g = 1; c.pistons.drawn && g <= c.pistons.generals; ++g) piston(What::General, g, std::to_string(g).c_str());

  std::vector<Control> shoes;
  const auto shoe = [&](int ref, const std::string& label, const std::string& colour) {
    Control x;
    x.what = What::Shoe;
    x.ref = ref;
    x.style = stock ? "stock-shoe" : "shoe";
    x.label = label;
    x.colour = colour;
    shoes.push_back(x);
  };
  for (const Division& d : c.divisions)
    if ((d.enclosed || d.encloseAll) && !c.stopsOf(d.id).empty()) shoe(d.id, d.name, d.colour);
  if (c.generalSwell) shoe(kGeneralSwellShoe, "General", "#8a8f98");
  if (c.pistons.crescendo) shoe(kCrescendoShoe, "Crescendo", "#a23b36");
  for (size_t i = 0; i < perspectives.size(); ++i)
    shoe(kPerspectiveShoe + static_cast<int>(i), perspectives[i].name, "#5a8f8f");

  // --- the middle of the console: the desk, the manuals, the pistons when
  // they are drawn, the shoes and the pedalboard, one under the other
  std::vector<const Division*> manuals;
  const Division* pedal = nullptr;
  for (const Division& d : c.divisions) {
    if (d.pedal) pedal = &d;
    else manuals.push_back(&d);
  }
  const int tall = out.height - 2 * kMargin;
  const int divisionals = c.console.keyboards ? c.pistons.divisionals : 0;
  const auto rail = [&](int size) { return divisionals > 0 ? size + 8 : 6; };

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
    m.pistonSize = stock ? 32 : k.w >= 16 ? 30 : 22;
    int wide = 0;
    if (c.console.keyboards) {
      for (const Division* d : manuals) wide = std::max(wide, naturalsIn(*d) * k.w);
      m.manualsH = static_cast<int>(manuals.size()) * (k.h + rail(m.pistonSize));
      if (pedal != nullptr) {
        const int units = std::max(1, pedalUnits(*pedal));
        // Nearly as wide as the manuals, and long as a pedal is.
        m.pedalUnit = stock ? std::max(4, k.w * 7 / 12) : std::max(4, std::min(k.w, wide * 9 / 10 / units));
        m.pedalKey = stock ? k.h + 8 : std::max(k.h + 8, m.pedalUnit * 6);
        m.pedalH = m.pedalKey + rail(m.pistonSize);
        wide = std::max(wide, units * m.pedalUnit);
      }
      wide = std::max(wide, divisionals * (m.pistonSize + 4) - 4);
    }
    m.shoeW = stock ? 46 : k.w >= 16 ? 60 : k.w >= 10 ? 46 : 34;
    m.shoeH = stock ? 61 : m.shoeW * 61 / 46;
    m.shoeCell = m.shoeH + 16;
    if (!pistons.empty()) wide = std::max(wide, 10 * (m.pistonSize + 4) - 4);
    if (!shoes.empty()) wide = std::max(wide, std::min(4, static_cast<int>(shoes.size())) * (m.shoeW + 18));
    if (wide == 0) return m;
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
  Middle middle = middleOf(stock ? kKeySets[2] : kKeySets[5]);
  for (const KeySet& k : kKeySets) {
    if (stock && k.w != 12) continue;
    const Middle m = middleOf(k);
    if (m.width > inner * 37 / 100 || m.height() > tall * 9 / 10) continue;
    middle = m;
    break;
  }
  out.naturalWidth = middle.keys.w;
  out.naturalHeight = middle.keys.h;
  out.pistonSize = middle.pistonSize;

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
  const bool lone = played.size() == 1 && pedalStops && c.console.pedalLeft;
  const auto sideOf = [&](int division) {
    if (pedal != nullptr && division == pedal->id) return c.console.pedalLeft ? 0 : 1;
    return main != nullptr && division == main->id && !lone ? 0 : 1;
  };
  if (pedalStops) jambs[sideOf(pedal->id)].divisions.push_back(pedal);
  for (const Division* d : played) jambs[sideOf(d->id)].divisions.push_back(d);
  for (Control& k : field) jambs[k.division == 0 ? 1 : sideOf(k.division)].field.push_back(k);
  const int jambW = (inner - (middle.width > 0 ? middle.width + 2 * kBetween : kBetween)) / 2;
  jambs[0].box = {kMargin, kMargin, jambW, tall};
  jambs[1].box = {out.width - kMargin - jambW, kMargin, jambW, tall};

  struct Fitted {
    Grid stops, couplers;
    std::vector<int> columns, rows;  // per division
    int couplerColumns = 1, couplerH = 0, used = 0;
    int leftOut = 0;
  };
  const auto fit = [&](const Jamb& j, std::pair<int, int> stopSize, std::pair<int, int> couplerSize) {
    Fitted f;
    f.stops = {stopSize.first, stopSize.second, gapOf(stopSize.first, c.console.style)};
    f.couplers = {couplerSize.first, couplerSize.second, gapOf(couplerSize.first, couplerStyle)};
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

  std::vector<std::pair<int, int>> stopSizes = controlSizes(c.console.style), couplerSizes = controlSizes(couplerStyle);
  // The room goes to the stops first.
  std::erase_if(couplerSizes, [](const auto& z) { return z.first > 96; });
  if (c.console.size > 0 && !stock) {
    // The player's size: the offered one nearest to it.
    std::pair<int, int> nearest = stopSizes.front();
    for (const auto& z : stopSizes)
      if (std::abs(z.first - c.console.size) < std::abs(nearest.first - c.console.size)) nearest = z;
    stopSizes = {nearest};
  }
  // The largest sizes that fit, the same in both jambs.
  Fitted best[2];
  int bestLeft = -1;
  for (size_t sum = 0; sum < stopSizes.size() + couplerSizes.size() - 1 && bestLeft != 0; ++sum)
    for (size_t z = 0; z < stopSizes.size() && bestLeft != 0; ++z) {
      if (sum < z || sum - z >= couplerSizes.size()) continue;
      // Couplers never larger than the stops.
      if (couplerSizes[sum - z].first > stopSizes[z].first && sum - z + 1 < couplerSizes.size()) continue;
      Fitted a = fit(jambs[0], stopSizes[z], couplerSizes[sum - z]), b = fit(jambs[1], stopSizes[z], couplerSizes[sum - z]);
      const int left = a.leftOut + b.leftOut;
      if (bestLeft < 0 || left < bestLeft) best[0] = std::move(a), best[1] = std::move(b), bestLeft = left;
    }
  out.stopWidth = best[0].stops.cellW;
  out.stopHeight = best[0].stops.cellH;
  out.couplerWidth = best[0].couplers.cellW;
  out.couplerHeight = best[0].couplers.cellH;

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
      out.blocks.push_back({"", "", j.box, 0});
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
      out.blocks.push_back({d.name, d.colour, box, kTitle});
      const int gapX = f.stops.gap + std::min(f.stops.cellW * 2 / 5, (box.w - 2 * kPad - f.stops.width(columns)) / (columns + 1));
      const int gapY = f.stops.gap + std::min(f.stops.cellH * 2 / 5, share / (rows + 1));
      const int stepX = f.stops.cellW + gapX, stepY = f.stops.cellH + gapY;
      const int gridW = columns * stepX - gapX, gridH = rows * stepY - gapY;
      const int left = box.x + (box.w - gridW) / 2;
      const int top = box.y + kTitle + kPad + (box.h - kTitle - 2 * kPad - gridH) / 2;
      const int mostRows = std::max(rows, (box.bottom() - kPad - top + gapY) / stepY);
      const std::vector<const Stop*> stops = ordered(c, d.id);
      const auto moved = [&](const Stop& one) {
        return one.cellX >= 0 && one.cellY >= 0 && one.cellX < columns && one.cellY < mostRows;
      };
      std::set<std::pair<int, int>> taken, given;
      for (const Stop* one : stops)
        if (moved(*one)) taken.insert({one->cellX, one->cellY});
      int next = 0;
      for (const Stop* one : stops) {
        std::pair<int, int> cell{one->cellX, one->cellY};
        if (!moved(*one) || !given.insert(cell).second) {
          do {
            cell = {next % columns, next / columns};
            ++next;
          } while (taken.count(cell) != 0);
        }
        Control k;
        k.what = What::Stop;
        k.ref = one->id;
        k.division = d.id;
        k.style = c.console.style;
        k.label = one->footage.empty() ? one->name : nameWithoutFootage(one->name);
        // One named by two lengths says them itself.
        k.footage = k.label == one->name && one->name.find(" + ") != std::string::npos ? std::string() : one->footage;
        k.reed = one->family == "reed";
        k.colour = c.console.tint == "family" ? familyColour(one->family) : c.console.tint == "wood" ? kWoodRing : d.colour;
        place(std::move(k), {left + cell.first * stepX, top + cell.second * stepY, f.stops.cellW, f.stops.cellH}, box);
      }
      y += box.h + kBetween;
    }
    if (!j.field.empty()) {
      // With no stops over them, the couplers' panel is the whole jamb.
      // Never over a division: what then has no room is counted.
      const int from = std::max(j.box.bottom() - f.couplerH, y);
      const Box band = j.divisions.empty() ? j.box : Box{j.box.x, from, j.box.w, std::max(0, j.box.bottom() - from)};
      out.blocks.push_back({"", "", band, 0});
      const int gridW = f.couplers.width(f.couplerColumns), left = band.x + (band.w - gridW) / 2;
      for (size_t i = 0; i < j.field.size(); ++i)
        place(j.field[i],
              f.couplers.at(left, band.y + kPad, static_cast<int>(i) % f.couplerColumns, static_cast<int>(i) / f.couplerColumns), band);
    }
  }

  // --- the middle, from the pedalboard up
  if (middle.width > 0) {
    const Box deck{kMargin + jambW + kBetween, kMargin, inner - 2 * jambW - 2 * kBetween, tall};
    out.blocks.push_back({"", "", deck, 0});
    const int spare = std::max(0, tall - middle.height());
    // What is over: most of it to the desk, some between the parts.
    const int air = middle.parts() > 1 ? std::min(60, spare / 4 / (middle.parts() - 1)) : 0;
    const int over = spare - air * std::max(0, middle.parts() - 1);
    if (c.console.keyboards && over >= 90) out.desk = {deck.x + kPad + 8, deck.y + kPad + 8, deck.w - 2 * kPad - 16, std::min(over - 24, deck.w * 3 / 5)};
    int y = deck.y + kPad + (out.desk.h > 0 ? over - (over - out.desk.h - 8) / 2 : over / 2);

    const int pistonSize = middle.pistonSize, step = pistonSize + 4;
    const KeySet keySet = middle.keys;
    const auto divisionalsOf = [&](const Division& d, int top) {
      const int x0 = deck.x + (deck.w - divisionals * step + 4) / 2;
      for (int n = 1; n <= divisionals; ++n) {
        Control k;
        k.what = What::Divisional;
        k.ref = n;
        k.division = d.id;
        k.style = stock ? "stock-piston" : "piston";
        k.label = std::to_string(n);
        k.colour = d.colour;
        place(std::move(k), {x0 + (n - 1) * step, top + 4, pistonSize, pistonSize}, deck);
      }
    };
    if (c.console.keyboards) {
      // The highest manual first, each over its own pistons.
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
        divisionalsOf(d, y + keySet.h);
        y += keySet.h + rail(pistonSize);
      }
      if (middle.manualsH > 0) y += kPart + air;
    }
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
    if (c.console.keyboards && pedal != nullptr) {
      const int unit = middle.pedalUnit, h = middle.pedalKey;
      int x = deck.x + (deck.w - pedalUnits(*pedal) * unit) / 2;
      const int last = pedal->firstNote + pedal->keys - 1;
      // Its pistons are over it, where the toes reach them.
      divisionalsOf(*pedal, y - 4);
      y += rail(pistonSize);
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
  }
  for (Control& k : out.controls) {
    k.viewX = std::clamp((2 * k.box.x + k.box.w) * 5 / (2 * std::max(1, out.width)), 0, 4);
    k.viewY = std::clamp((2 * k.box.y + k.box.h) * 5 / (2 * std::max(1, out.height)), 0, 4);
  }
  return out;
}

std::string fittingStyle(const Composite& c, const std::vector<Perspective>& perspectives) {
  Composite tried = c;
  tried.console.size = 0;
  const std::string carved = c.console.style == "ringed" ? "ringed" : "ivory";
  tried.console.style = tried.console.couplers = carved;
  const ConsoleLayout l = layOut(tried, perspectives);
  return l.leftOut == 0 && l.stopWidth >= 65 ? carved : "round";
}

}  // namespace composite
