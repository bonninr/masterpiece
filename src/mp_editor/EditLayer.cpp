#include "EditLayer.h"

#include "../mp_ui/Mobile.h"

#include <algorithm>
#include <array>
#include <set>

namespace mp::editor {

namespace {

constexpr float kHandle = 8.0f;
constexpr int kSnap = 5;
const juce::Colour kMark(0xff39a7ff), kGuide(0xffff5fa2);

// Bright beside dark, so that it shows on any wood.
void outline(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c, float width) {
  g.setColour(juce::Colours::black.withAlpha(0.55f));
  g.drawRect(r.expanded(width), width + 1.0f);
  g.setColour(c);
  g.drawRect(r.expanded(width), width);
}

}  // namespace

EditLayer::EditLayer(Host& host, mp::ui::ConsoleView& console) : host_(host), console_(console) {
  setWantsKeyboardFocus(true);
  setTitle(TRANS("Console"));
}

void EditLayer::refresh() {
  placed_.clear();
  auto* s = host_.session();
  if (s == nullptr) return;
  const auto look = s->look();
  std::map<Id, size_t> manuals;
  std::map<Id, Id> with;
  const auto all = console_.drawn();
  // A manual drawn key by key is one thing.
  const auto manual = [&](Id keyboard, const Drawn& d) {
    const auto [it, fresh] = manuals.emplace(keyboard, placed_.size());
    if (fresh) placed_.push_back({{Thing::Kind::Keyboard, keyboard}, d.touch, d.bounds, false, 0, {}});
    auto& p = placed_[it->second];
    p.bounds = p.bounds.getUnion(d.touch);
    p.whole = p.whole.getUnion(d.bounds);
    p.drawn.push_back(d);
  };
  for (const auto& d : all) {
    if (d.kind == Drawn::Kind::Keyboard) {
      manual(d.id, d);
      continue;
    }
    if (d.kind == Drawn::Kind::Picture && d.switchId != 0)
      if (const auto key = look->keyboardKeys.find(d.switchId); key != look->keyboardKeys.end() && s->stopOf(d.id) == 0) {
        manual(key->second.keyboardId, d);
        continue;
      }
    placed_.push_back({{d.kind == Drawn::Kind::Text ? Thing::Kind::Text : Thing::Kind::Picture, d.id}, d.touch, d.bounds, d.background, 0, {d}});
  }
  for (const auto& d : all)
    if (d.kind == Drawn::Kind::Picture && !d.background)
      for (const Id t : s->textsOf(d.id)) with.emplace(t, d.id);
  for (auto& p : placed_)
    if (const auto it = with.find(p.thing.id); p.thing.kind == Thing::Kind::Text && it != with.end()) p.with = it->second;
  const size_t had = marked_.size();
  std::erase_if(marked_, [this](Thing t) { return find(t) == nullptr; });
  if (hover_ && find(*hover_) == nullptr) hover_.reset();
  if (marked_.size() != had) host_.marksChanged();
  repaint();
}

const EditLayer::Placed* EditLayer::find(Thing thing) const {
  const auto it = std::find_if(placed_.begin(), placed_.end(), [&](const Placed& p) { return p.thing == thing; });
  return it != placed_.end() ? &*it : nullptr;
}

juce::Rectangle<int> EditLayer::boundsOf(Thing thing) const {
  const auto* p = find(thing);
  return p != nullptr ? p->bounds : juce::Rectangle<int>();
}

juce::Rectangle<int> EditLayer::wholeFor(Thing thing, juce::Rectangle<int> touch) const {
  const auto* p = find(thing);
  if (p == nullptr || p->bounds == p->whole || p->bounds.isEmpty()) return touch;
  const double x = static_cast<double>(touch.getWidth()) / p->bounds.getWidth(), y = static_cast<double>(touch.getHeight()) / p->bounds.getHeight();
  return {touch.getX() - juce::roundToInt((p->bounds.getX() - p->whole.getX()) * x), touch.getY() - juce::roundToInt((p->bounds.getY() - p->whole.getY()) * y),
          std::max(1, juce::roundToInt(p->whole.getWidth() * x)), std::max(1, juce::roundToInt(p->whole.getHeight() * y))};
}

std::vector<Id> EditLayer::backdrops() const {
  std::vector<Id> out;
  for (const auto& p : placed_)
    if (p.background) out.push_back(p.thing.id);
  return out;
}

void EditLayer::setPlaying(bool playing) {
  if (std::exchange(playing_, playing) == playing) return;
  if (playing) mark({});
  hover_.reset();
  setInterceptsMouseClicks(!playing, !playing);
  repaint();
}

bool EditLayer::isMarked(Thing thing) const { return std::find(marked_.begin(), marked_.end(), thing) != marked_.end(); }

void EditLayer::mark(std::vector<Thing> things) {
  std::erase_if(things, [this](Thing t) { return find(t) == nullptr; });
  if (things == marked_) return;
  marked_ = std::move(things);
  if (auto* s = host_.session()) s->settle();
  repaint();
  host_.marksChanged();
}

void EditLayer::markAll() {
  std::vector<Thing> all;
  for (const auto& p : placed_)
    if (!p.background && p.with == 0) all.push_back(p.thing);
  mark(std::move(all));
}

std::optional<Thing> EditLayer::at(juce::Point<int> p, bool backdrops) const {
  for (const bool back : {false, true}) {
    if (back && !backdrops) break;
    for (auto it = placed_.rbegin(); it != placed_.rend(); ++it) {
      if (it->background != back || !it->bounds.contains(p)) continue;
      // The name written on a knob is the knob's.
      if (it->with != 0 && !isMarked(it->thing)) return Thing{Thing::Kind::Picture, it->with};
      return it->thing;
    }
  }
  return std::nullopt;
}

// ------------------------------------------------------------- where it is

juce::Point<int> EditLayer::onPage(juce::Point<float> here) const {
  const auto p = console_.getLocalPoint(this, here);
  return {juce::roundToInt(std::floor(p.x)), juce::roundToInt(std::floor(p.y))};
}

juce::Rectangle<float> EditLayer::onLayer(juce::Rectangle<int> page) const {
  return juce::Rectangle<float>(getLocalPoint(&console_, page.getTopLeft().toFloat()), getLocalPoint(&console_, page.getBottomRight().toFloat()));
}

float EditLayer::scale() const {
  const float w = onLayer({0, 0, 1000, 1000}).getWidth() / 1000.0f;
  return w > 0.0f ? w : 1.0f;
}

juce::Point<int> EditLayer::middle() const {
  auto seen = getLocalBounds();
  if (auto* view = findParentComponentOfClass<juce::Viewport>()) seen = view->getViewArea();
  return onPage(seen.getCentre().toFloat());
}

std::vector<juce::Rectangle<float>> EditLayer::handles() const {
  if (marked_.size() != 1 || marked_[0].kind == Thing::Kind::Keyboard) return {};
  const auto r = onLayer(boundsOf(marked_[0])).expanded(2.0f);
  const std::array<juce::Point<float>, 8> at{r.getTopLeft(), {r.getCentreX(), r.getY()}, r.getTopRight(), {r.getRight(), r.getCentreY()},
                                             r.getBottomRight(), {r.getCentreX(), r.getBottom()}, r.getBottomLeft(), {r.getX(), r.getCentreY()}};
  std::vector<juce::Rectangle<float>> out;
  for (const auto& p : at) out.push_back(juce::Rectangle<float>(kHandle, kHandle).withCentre(p));
  return out;
}

int EditLayer::handleAt(juce::Point<float> here) const {
  const auto all = handles();
  if (all.empty()) return -1;
  // On a small thing the corners are enough: its middle is to be taken hold of.
  const auto r = onLayer(boundsOf(marked_[0]));
  const bool small = r.getWidth() < 5 * kHandle || r.getHeight() < 5 * kHandle;
  for (const int i : {4, 2, 6, 0, 3, 5, 1, 7}) {
    if (small && i % 2 == 1) continue;
    if (all[static_cast<size_t>(i)].expanded(small ? 1.0f : 3.0f).contains(here)) return i;
  }
  return -1;
}

juce::Rectangle<int> EditLayer::sized(juce::Point<int> by, bool free) const {
  auto r = hold_;
  const bool left = handle_ == 0 || handle_ == 6 || handle_ == 7, right = handle_ >= 2 && handle_ <= 4;
  const bool top = handle_ <= 2, bottom = handle_ >= 4 && handle_ <= 6;
  int w = std::max(4, r.getWidth() + (right ? by.x : left ? -by.x : 0));
  int h = std::max(4, r.getHeight() + (bottom ? by.y : top ? -by.y : 0));
  if (!free && handle_ % 2 == 0 && r.getWidth() > 0 && r.getHeight() > 0) {
    // At a corner it keeps its shape.
    const double grow = std::max(static_cast<double>(w) / r.getWidth(), static_cast<double>(h) / r.getHeight());
    w = std::max(4, juce::roundToInt(r.getWidth() * grow));
    h = std::max(4, juce::roundToInt(r.getHeight() * grow));
  }
  return {left ? r.getRight() - w : r.getX(), top ? r.getBottom() - h : r.getY(), w, h};
}

juce::Point<int> EditLayer::snapped(juce::Point<int> by) {
  guides_.clear();
  const int reach = std::max(1, juce::roundToInt(static_cast<float>(kSnap) / scale()));
  const auto mine = hold_ + by;
  int stepX = reach + 1, stepY = reach + 1;
  juce::Line<int> lineX, lineY;
  const auto edges = [](int a, int size) { return std::array<int, 3>{a, a + size / 2, a + size}; };
  const auto mx = edges(mine.getX(), mine.getWidth()), my = edges(mine.getY(), mine.getHeight());
  for (const auto& p : placed_) {
    if (p.thing.kind == Thing::Kind::Text || isMarked(p.thing) || p.bounds.isEmpty()) continue;
    // A far thing says nothing of where this one goes.
    const auto near = mine.expanded(std::max(400, mine.getWidth() * 6), std::max(400, mine.getHeight() * 6));
    if (!p.background && !near.intersects(p.bounds)) continue;
    const auto ox = edges(p.bounds.getX(), p.bounds.getWidth()), oy = edges(p.bounds.getY(), p.bounds.getHeight());
    for (size_t i = 0; i < 3; ++i)
      for (size_t k = 0; k < 3; ++k) {
        // A middle goes with a middle, a side with a side.
        if ((i == 1) != (k == 1)) continue;
        if (const int d = ox[k] - mx[i]; std::abs(d) < std::abs(stepX)) {
          stepX = d;
          lineX = {ox[k], std::min(mine.getY(), p.bounds.getY()), ox[k], std::max(mine.getBottom(), p.bounds.getBottom())};
        }
        if (const int d = oy[k] - my[i]; std::abs(d) < std::abs(stepY)) {
          stepY = d;
          lineY = {std::min(mine.getX(), p.bounds.getX()), oy[k], std::max(mine.getRight(), p.bounds.getRight()), oy[k]};
        }
      }
  }
  if (std::abs(stepX) <= reach) {
    by.x += stepX;
    guides_.push_back(lineX);
  }
  if (std::abs(stepY) <= reach) {
    by.y += stepY;
    guides_.push_back(lineY);
  }
  return by;
}

// ----------------------------------------------------------------- drawing

void EditLayer::paint(juce::Graphics& g) {
  // The mode shows by its frame.
  g.setColour((playing_ ? juce::Colour(0xff4caf50) : kMark).withAlpha(0.8f));
  g.drawRect(getLocalBounds(), 2);
  const auto shift = doing_ == Doing::Moving ? by_ : juce::Point<int>();
  if (hover_ && !isMarked(*hover_) && doing_ == Doing::Nothing) outline(g, onLayer(boundsOf(*hover_)), juce::Colours::white.withAlpha(0.9f), 1.0f);
  for (const auto& t : marked_) {
    const auto r = onLayer(doing_ == Doing::Sizing ? sized(by_, false) : boundsOf(t) + shift);
    g.setColour(kMark.withAlpha(0.12f));
    g.fillRect(r);
    outline(g, r, kMark, 1.5f);
  }
  if (doing_ == Doing::Nothing || doing_ == Doing::Pressing) {
    const bool small = marked_.size() == 1 && std::min(onLayer(boundsOf(marked_[0])).getWidth(), onLayer(boundsOf(marked_[0])).getHeight()) < 5 * kHandle;
    const auto all = handles();
    for (size_t i = 0; i < all.size(); ++i) {
      if (small && i % 2 == 1) continue;
      g.setColour(juce::Colours::white);
      g.fillRect(all[i]);
      g.setColour(kMark.darker(0.4f));
      g.drawRect(all[i], 1.0f);
    }
  }
  if (doing_ == Doing::Moving || doing_ == Doing::Sizing)
    for (const auto& line : guides_) {
      const auto a = getLocalPoint(&console_, line.getStart().toFloat()), b = getLocalPoint(&console_, line.getEnd().toFloat());
      g.setColour(kGuide);
      g.drawLine({a, b}, 1.0f);
    }
  if (doing_ == Doing::Marking) {
    const auto r = onLayer(area_);
    g.setColour(kMark.withAlpha(0.18f));
    g.fillRect(r);
    g.setColour(kMark);
    g.drawRect(r, 1.0f);
  }
}

void EditLayer::setHover(std::optional<Thing> thing) {
  if (thing == hover_) return;
  hover_ = thing;
  repaint();
}

juce::String EditLayer::getTooltip() { return hover_ && doing_ == Doing::Nothing ? host_.nameOf(*hover_) : juce::String(); }

// --------------------------------------------------------------- the mouse

void EditLayer::mouseMove(const juce::MouseEvent& e) {
  if (const int h = handleAt(e.position); h >= 0) {
    static const juce::MouseCursor::StandardCursorType shape[] = {
        juce::MouseCursor::TopLeftCornerResizeCursor, juce::MouseCursor::UpDownResizeCursor,      juce::MouseCursor::TopRightCornerResizeCursor,
        juce::MouseCursor::LeftRightResizeCursor,     juce::MouseCursor::BottomRightCornerResizeCursor, juce::MouseCursor::UpDownResizeCursor,
        juce::MouseCursor::BottomLeftCornerResizeCursor, juce::MouseCursor::LeftRightResizeCursor};
    setMouseCursor(shape[h]);
    setHover(std::nullopt);
    return;
  }
  const auto thing = at(onPage(e.position), false);
  setMouseCursor(thing ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
  setHover(thing);
}

void EditLayer::mouseExit(const juce::MouseEvent&) { setHover(std::nullopt); }

void EditLayer::mouseDown(const juce::MouseEvent& e) {
  if (isShowing()) grabKeyboardFocus();
  auto* s = host_.session();
  if (s == nullptr) return;
  s->settle();
  start_ = onPage(e.position);
  by_ = {};
  doing_ = Doing::Nothing;
  if (e.mods.isPopupMenu()) {
    const auto thing = at(start_, false);
    if (thing && !isMarked(*thing)) mark({*thing});
    if (!thing && !std::any_of(marked_.begin(), marked_.end(), [&](Thing t) { return boundsOf(t).contains(start_); })) mark({});
    host_.menu(e.getScreenPosition(), start_);
    return;
  }
  if (handle_ = handleAt(e.position); handle_ >= 0) {
    hold_ = boundsOf(marked_[0]);
    doing_ = Doing::Sizing;
    guides_.clear();
    return;
  }
  const bool more = e.mods.isShiftDown() || e.mods.isCommandDown();
  auto thing = at(start_, false);
  // A backdrop that is marked is moved like anything else.
  if (!thing)
    for (const auto& t : marked_)
      if (const auto* p = find(t); p != nullptr && p->background && p->bounds.contains(start_)) thing = t;
  if (!thing) {
    before_ = more ? marked_ : std::vector<Thing>();
    mark(before_);
    area_ = {start_, start_};
    doing_ = Doing::Marking;
    return;
  }
  if (more) {
    auto all = marked_;
    if (isMarked(*thing)) std::erase(all, *thing);
    else all.push_back(*thing);
    mark(std::move(all));
    if (!isMarked(*thing)) return;
  } else if (!isMarked(*thing)) {
    mark({*thing});
  }
  hold_ = boundsOf(*thing);
  doing_ = Doing::Pressing;
}

void EditLayer::mouseDrag(const juce::MouseEvent& e) {
  auto* s = host_.session();
  if (s == nullptr) return;
  auto by = onPage(e.position) - start_;
  if (doing_ == Doing::Marking) {
    area_ = juce::Rectangle<int>(start_, start_ + by);
    auto all = before_;
    for (const auto& p : placed_) {
      if (p.background || p.with != 0 || !area_.intersects(p.bounds)) continue;
      if (std::find(all.begin(), all.end(), p.thing) == all.end()) all.push_back(p.thing);
    }
    mark(std::move(all));
    repaint();
    return;
  }
  if (doing_ == Doing::Sizing) {
    by_ = by;
    repaint();
    return;
  }
  if (doing_ == Doing::Pressing) {
    if (e.getDistanceFromDragStart() < 4) return;
    doing_ = Doing::Moving;
    held_.clear();
    std::set<Id> texts;
    for (const auto& t : marked_) {
      const auto* p = find(t);
      if (p == nullptr) continue;
      held_.insert(held_.end(), p->drawn.begin(), p->drawn.end());
      if (t.kind == Thing::Kind::Text) texts.insert(t.id);
    }
    for (const auto& p : placed_)
      if (p.with != 0 && isMarked({Thing::Kind::Picture, p.with}) && texts.insert(p.thing.id).second)
        held_.insert(held_.end(), p.drawn.begin(), p.drawn.end());
  }
  if (doing_ != Doing::Moving) return;
  if (e.mods.isShiftDown()) (std::abs(by.x) > std::abs(by.y) ? by.y : by.x) = 0;
  guides_.clear();
  const auto free = by;
  if (!e.mods.isCommandDown()) by = snapped(by);
  // Straight along one line it stays on it.
  if (e.mods.isShiftDown()) (std::abs(free.x) > std::abs(free.y) ? by.y : by.x) = 0;
  // A part of it stays on the page, to take hold of again.
  const auto page = console_.artworkBounds();
  const int keepX = std::min(8, hold_.getWidth()), keepY = std::min(8, hold_.getHeight());
  if (!page.isEmpty()) {
    by.x = std::clamp(by.x, page.getX() + keepX - hold_.getRight(), page.getRight() - keepX - hold_.getX());
    by.y = std::clamp(by.y, page.getY() + keepY - hold_.getBottom(), page.getBottom() - keepY - hold_.getY());
  }
  setMouseCursor(e.mods.isAltDown() ? juce::MouseCursor::CopyingCursor : juce::MouseCursor::DraggingHandCursor);
  by_ = by;
  console_.shift(held_, by_);
  repaint();
}

void EditLayer::mouseUp(const juce::MouseEvent& e) {
  const auto did = std::exchange(doing_, Doing::Nothing);
  guides_.clear();
  setMouseCursor(juce::MouseCursor::NormalCursor);
  repaint();
  if (host_.session() == nullptr || (did != Doing::Moving && did != Doing::Sizing)) return;
  const int layout = console_.drawnLayout();
  if (did == Doing::Sizing) {
    const auto r = sized(by_, false);
    const Thing thing = marked_.empty() ? Thing{} : marked_[0];
    if (r == hold_) return;
    const auto all = wholeFor(thing, r), had = wholeFor(thing, hold_);
    host_.edit([&](EditSession& s) {
      s.place(thing, all.getX() != had.getX() ? std::optional<int>(all.getX()) : std::nullopt, all.getY() != had.getY() ? std::optional<int>(all.getY()) : std::nullopt,
              all.getWidth(), all.getHeight(), layout);
    });
    return;
  }
  console_.shift(held_, {});
  held_.clear();
  const auto by = by_;
  by_ = {};
  if (by == juce::Point<int>()) return;
  std::vector<Thing> made;
  const bool copy = e.mods.isAltDown();
  host_.edit([&](EditSession& s) {
    if (copy) {
      made = s.clone(marked_, by.x, by.y);
      return;
    }
    std::vector<Way> ways;
    for (const auto& t : marked_) ways.push_back({t, by.x, by.y});
    s.move(ways, layout);
  });
  if (!made.empty()) mark(std::move(made));
}

void EditLayer::mouseDoubleClick(const juce::MouseEvent& e) {
  if (e.mods.isPopupMenu() || host_.session() == nullptr) return;
  const auto p = onPage(e.position);
  // A second time on the name of a knob is on the name itself; on the wood
  // it takes the wood.
  for (auto it = placed_.rbegin(); it != placed_.rend(); ++it)
    if (it->with != 0 && it->bounds.contains(p) && isMarked({Thing::Kind::Picture, it->with})) {
      mark({it->thing});
      host_.open(it->thing);
      return;
    }
  if (const auto thing = at(p, true)) {
    mark({*thing});
    host_.open(*thing);
  }
}

void EditLayer::nudge(juce::Point<int> by) {
  if (marked_.empty()) return;
  host_.edit([&](EditSession& s) {
    std::vector<Way> ways;
    for (const auto& t : marked_) ways.push_back({t, by.x, by.y});
    s.move(ways, console_.drawnLayout(), "nudge");
  });
}

}  // namespace mp::editor
