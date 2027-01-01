#include "Layouts.h"

#include <algorithm>
#include <climits>
#include <cstdlib>

namespace mp::editor {

Rows inRows(int count, juce::Rectangle<int> space, int most, int across) {
  Rows out;
  if (count <= 0) return out;
  constexpr int kLeast = 24;
  for (int size = std::max(most, kLeast);; size -= 2) {
    // The stem and the shadow of a knob want some room round it.
    const int right = size * 29 / 20, down = size * 13 / 10;
    const int fit = std::clamp((space.getWidth() + right - size) / right, 1, across);
    const int rows = (count + fit - 1) / fit;
    if (rows * down - (down - size) > space.getHeight() && size - 2 >= kLeast) continue;
    const int columns = (count + rows - 1) / rows;
    out.size = size;
    for (int i = 0; i < count; ++i) {
      const int row = i / columns, in = std::min(columns, count - row * columns);
      out.at.emplace_back(space.getCentreX() - (in * right - (right - size)) / 2 + (i % columns) * right,
                          space.getCentreY() - (rows * down - (down - size)) / 2 + row * down);
    }
    return out;
  }
}

namespace {

using Rect = juce::Rectangle<int>;

int areaOf(const Rect& r) { return r.getWidth() * r.getHeight(); }
int gapFor(juce::Point<int> size) { return std::max(6, std::min(size.x, size.y) / 6); }

// The smallest picture that a place is on, or else the page.
Rect panelAt(juce::Point<int> at, const Ground& on) {
  Rect best = on.page;
  for (const auto& p : on.pictures)
    if (p.contains(at) && areaOf(p) < areaOf(best)) best = p;
  return best.getIntersection(on.page);
}

// From one to the next, as the neighbours stand.
juce::Point<int> stepOf(const std::vector<Rect>& near, juce::Point<int> size) {
  const auto next = [&](bool across) {
    const int own = across ? size.x : size.y, other = across ? size.y : size.x;
    int best = INT_MAX;
    const size_t count = std::min<size_t>(near.size(), 64);
    for (size_t i = 0; i < count; ++i)
      for (size_t k = i + 1; k < count; ++k) {
        const auto by = near[i].getCentre() - near[k].getCentre();
        const int along = std::abs(across ? by.x : by.y), beside = std::abs(across ? by.y : by.x);
        if (beside <= other / 3 && along >= own) best = std::min(best, along);
      }
    return best > 2 * own ? own + gapFor(size) : best;
  };
  return {next(true), next(false)};
}

}  // namespace

std::vector<Rect> freePlaces(int count, juce::Point<int> size, std::vector<Rect> near, const Ground& on) {
  if (near.empty()) near.push_back(on.page.withSizeKeepingCentre(size.x, size.y));
  const auto step = stepOf(on.knobs.empty() ? near : on.knobs, size);
  juce::Point<int> corner = near.front().getCentre();
  for (const auto& r : near) corner = {std::min(corner.x, r.getCentreX()), std::min(corner.y, r.getCentreY())};
  auto taken = on.taken;
  // A picture that none of the neighbours is on is not to be covered.
  std::vector<Rect> pictures;
  for (const auto& p : on.pictures)
    if (std::none_of(near.begin(), near.end(), [&](const Rect& r) { return p.contains(r.getCentre()); })) pictures.push_back(p);
  const auto isFree = [&](const Rect& r, bool all) {
    const auto under = [&](const Rect& t) { return t.intersects(r.reduced(1)); };
    return std::none_of(taken.begin(), taken.end(), under) && (!all || std::none_of(pictures.begin(), pictures.end(), under));
  };

  // The nearest place on the whole page.
  const auto anywhere = [&](juce::Point<int> from) {
    std::optional<Rect> best;
    double least = 1e18;
    for (int y = on.page.getY(); y + size.y <= on.page.getBottom(); y += std::max(8, size.y / 3))
      for (int x = on.page.getX(); x + size.x <= on.page.getRight(); x += std::max(8, size.x / 3)) {
        const Rect r(x, y, size.x, size.y);
        const double far = r.getCentre().toDouble().getDistanceSquaredFrom(from.toDouble());
        if (far >= least || !isFree(r, false)) continue;
        best = r;
        least = far;
      }
    return best;
  };

  const auto beside = [&](const Rect& r, int by) {
    return std::any_of(near.begin(), near.end(), [&](const Rect& k) {
      const auto off = k.getCentre() - r.getCentre().translated(by, 0);
      return 4 * std::abs(off.x) <= step.x && 4 * std::abs(off.y) <= step.y;
    });
  };

  std::vector<Rect> out;
  for (int n = 0; n < count; ++n) {
    std::optional<Rect> best;
    double least = 1e18;
    for (const bool within : {true, false}) {
      for (const auto& k : near) {
        const auto c = k.getCentre();
        const auto area = within ? panelAt(c, on).reduced(2) : on.page;
        for (int dy = -3; dy <= 3; ++dy)
          for (int dx = -3; dx <= 3; ++dx) {
            const Rect r(c.x + dx * step.x - size.x / 2, c.y + dy * step.y - size.y / 2, size.x, size.y);
            if (!area.contains(r)) continue;
            // The nearest, and of these the first as they are read; above and
            // to the left of all of them last.
            const double x = static_cast<double>(r.getCentreX() - corner.x) / step.x, y = static_cast<double>(r.getCentreY() - corner.y) / step.y;
            double cost = 10.0 * std::max(std::abs(dx), std::abs(dy)) + (dx != 0 && dy != 0 ? 4.0 : 0.0) + (y < -0.25 ? 6.0 - y : y) + (x < -0.25 ? 3.0 - x : 0.1 * x);
            // A hole in a row before all of them.
            if (beside(r, -step.x) && beside(r, step.x)) cost -= 8.0;
            if (cost >= least || !isFree(r, true)) continue;
            best = r;
            least = cost;
          }
      }
      if (best) break;
    }
    if (!best) best = anywhere(near.front().getCentre());
    if (!best) best = near.front().withSizeKeepingCentre(size.x, size.y).translated(12 * (n + 1), 12 * (n + 1)).constrainedWithin(on.page);
    out.push_back(*best);
    taken.push_back(*best);
    near.push_back(*best);
  }
  return out;
}

std::optional<Rect> underTitle(Rect title, juce::Point<int> size, const Ground& on) {
  const int gap = gapFor(size);
  std::optional<Rect> panel;
  for (const auto& p : on.pictures)
    if (p.contains(title.getCentre()) && p.getBottom() - title.getBottom() >= size.y + gap && p.getWidth() >= size.x + 2 * gap && (!panel || areaOf(p) < areaOf(*panel)))
      panel = p;
  if (!panel) return std::nullopt;
  // A full row of them would be in the middle.
  const int across = std::max(1, (panel->getWidth() - gap) / (size.x + gap));
  return Rect(panel->getCentreX() - (across * (size.x + gap) - gap) / 2, title.getBottom() + gap, size.x, size.y);
}

}  // namespace mp::editor
