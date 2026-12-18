// SPDX-License-Identifier: GPL-3.0-only
#include "Toolbars.h"

#include "../mp_audio/SystemMemory.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>

namespace mp::ui {

// ---------------------------------------------------------------- catalogue

const std::vector<ToolbarInfo>& toolbarCatalog() {
  static const std::vector<ToolbarInfo> catalog{
      {"perf", "Performance", {"load", "voices", "late", "memory", "releasetail"}},
      {"midi", "MIDI", {"lights", "notesoff", "midisettings"}},
      {"comb", "Combinations", {"levels", "generals", "set", "cancel", "prevnext", "crescendo"}},
      {"tuning", "Tuning", {"transpose", "temperament"}},
      {"recorder", "Recorder", {"recmidi", "play", "stop", "recaudio", "rectime", "recorderwindow"}},
      {"organ", "Organ", {"open", "organsettings", "reverb"}},
  };
  return catalog;
}

const ToolbarInfo* findToolbar(const std::string& key) {
  for (const auto& t : toolbarCatalog())
    if (t.key == key) return &t;
  return nullptr;
}

juce::String toolbarItemName(const std::string& item) {
  static const std::vector<std::pair<std::string, const char*>> names{
      {"load", "Processor load"},   {"voices", "Voices"},
      {"late", "Late blocks"},      {"releasetail", "Release tail"},
      {"memory", "Free memory"},
      {"lights", "MIDI lights"},    {"notesoff", "All notes off"},
      {"midisettings", "MIDI settings"},
      {"levels", "Memory level"},   {"generals", "General pistons"},
      {"set", "Set"},               {"cancel", "General cancel"},
      {"prevnext", "Previous and next"}, {"crescendo", "Crescendo step"},
      {"transpose", "Transpose"},   {"temperament", "Temperament"},
      {"recmidi", "Record MIDI"},   {"play", "Play"},
      {"stop", "Stop"},             {"recaudio", "Record audio"},
      {"rectime", "Recording time"}, {"recorderwindow", "Recorder window"},
      {"open", "Open organ"},       {"organsettings", "Organ settings"},
      {"reverb", "Reverb"},
  };
  for (const auto& [key, name] : names)
    if (key == item) return juce::translate(name);
  return juce::String(item);
}

ToolbarConfig* ToolbarSetup::find(const std::string& key) {
  for (auto& b : bars)
    if (b.key == key) return &b;
  return nullptr;
}

const ToolbarConfig* ToolbarSetup::find(const std::string& key) const {
  for (const auto& b : bars)
    if (b.key == key) return &b;
  return nullptr;
}

ToolbarConfig defaultToolbar(const std::string& key) {
  ToolbarConfig c;
  c.key = key;
  if (const auto* info = findToolbar(key)) c.items = info->items;
  return c;
}

ToolbarSetup defaultToolbarSetup() {
  ToolbarSetup s;
  for (const auto& t : toolbarCatalog()) s.bars.push_back(defaultToolbar(t.key));
  return s;
}

const char* edgeKey(ToolbarEdge edge) {
  switch (edge) {
    case ToolbarEdge::Bottom: return "bottom";
    case ToolbarEdge::Left: return "left";
    case ToolbarEdge::Right: return "right";
    case ToolbarEdge::Floating: return "float";
    default: return "top";
  }
}

std::string writeToolbarSetup(const ToolbarSetup& setup) {
  std::string out;
  for (const auto& b : setup.bars) {
    if (!out.empty()) out += ';';
    out += b.key + ':' + (b.shown ? "1" : "0") + ':' + edgeKey(b.edge) + ':';
    for (size_t i = 0; i < b.items.size(); ++i) out += (i > 0 ? "," : "") + b.items[i];
    if (!b.floatBounds.isEmpty())
      out += ':' + std::to_string(b.floatBounds.getX()) + ',' + std::to_string(b.floatBounds.getY()) + ',' +
             std::to_string(b.floatBounds.getWidth()) + ',' + std::to_string(b.floatBounds.getHeight());
  }
  return out;
}

namespace {
std::vector<std::string> split(const std::string& s, char by) {
  std::vector<std::string> out;
  size_t at = 0;
  while (true) {
    const size_t next = s.find(by, at);
    out.push_back(s.substr(at, next == std::string::npos ? std::string::npos : next - at));
    if (next == std::string::npos) break;
    at = next + 1;
  }
  return out;
}
}  // namespace

ToolbarSetup readToolbarSetup(const std::string& text) {
  auto setup = defaultToolbarSetup();
  if (text.empty()) return setup;
  for (const auto& part : split(text, ';')) {
    const auto f = split(part, ':');
    if (f.size() != 4 && f.size() != 5) continue;
    const auto* info = findToolbar(f[0]);
    auto* bar = setup.find(f[0]);
    if (info == nullptr || bar == nullptr) continue;
    bar->shown = f[1] == "1";
    bar->edge = f[2] == "bottom" ? ToolbarEdge::Bottom
              : f[2] == "left"   ? ToolbarEdge::Left
              : f[2] == "right"  ? ToolbarEdge::Right
              : f[2] == "float"  ? ToolbarEdge::Floating
                                 : ToolbarEdge::Top;
    bar->floatBounds = {};
    if (f.size() == 5) {
      const auto n = split(f[4], ',');
      if (n.size() == 4) {
        int v[4] = {};
        bool ok = true;
        for (size_t i = 0; i < 4 && ok; ++i) {
          char* end = nullptr;
          const long x = std::strtol(n[i].c_str(), &end, 10);
          ok = !n[i].empty() && end != nullptr && *end == 0 && x > -100000 && x < 100000;
          v[i] = static_cast<int>(x);
        }
        if (ok && v[2] > 0 && v[3] > 0) bar->floatBounds = {v[0], v[1], v[2], v[3]};
      }
    }
    bar->items.clear();
    std::set<std::string> seen;
    if (!f[3].empty())
      for (const auto& item : split(f[3], ','))
        if (std::find(info->items.begin(), info->items.end(), item) != info->items.end() && seen.insert(item).second)
          bar->items.push_back(item);
  }
  return setup;
}

std::vector<juce::Rectangle<int>> layoutToolbars(juce::Rectangle<int>& area, const std::vector<ToolbarFit>& fits) {
  std::vector<juce::Rectangle<int>> out(fits.size());
  // One edge: the toolbars in lines along it, then the lines taken from the
  // area, the first line at the edge.
  const auto edge = [&](ToolbarEdge which) {
    const bool row = which == ToolbarEdge::Top || which == ToolbarEdge::Bottom;
    const int room = row ? area.getWidth() : area.getHeight();
    std::vector<int> line(fits.size(), -1), at(fits.size(), 0), depth;
    int cursor = 0;
    for (size_t i = 0; i < fits.size(); ++i) {
      if (fits[i].edge != which) continue;
      const int len = juce::jlimit(0, juce::jmax(0, room), fits[i].length);
      if (depth.empty() || (cursor > 0 && cursor + len > room)) {
        depth.push_back(0);
        cursor = 0;
      }
      line[i] = static_cast<int>(depth.size()) - 1;
      at[i] = cursor;
      cursor += len;
      depth.back() = juce::jmax(depth.back(), row ? kToolbarRowHeight : fits[i].depth);
    }
    std::vector<juce::Rectangle<int>> strips;
    for (const int d : depth) {
      const int take = juce::jmin(d, row ? area.getHeight() : area.getWidth());
      strips.push_back(which == ToolbarEdge::Top      ? area.removeFromTop(take)
                       : which == ToolbarEdge::Bottom ? area.removeFromBottom(take)
                       : which == ToolbarEdge::Left   ? area.removeFromLeft(take)
                                                      : area.removeFromRight(take));
    }
    for (size_t i = 0; i < fits.size(); ++i) {
      if (line[i] < 0) continue;
      const auto s = strips[static_cast<size_t>(line[i])];
      const int len = juce::jlimit(0, juce::jmax(0, room), fits[i].length);
      out[i] = row ? juce::Rectangle<int>(s.getX() + at[i], s.getY(), juce::jmin(len, s.getWidth() - at[i]), s.getHeight())
                   : juce::Rectangle<int>(s.getX(), s.getY() + at[i], s.getWidth(), juce::jmin(len, s.getHeight() - at[i]));
      out[i] = out[i].withWidth(juce::jmax(0, out[i].getWidth())).withHeight(juce::jmax(0, out[i].getHeight()));
    }
  };
  edge(ToolbarEdge::Top);
  edge(ToolbarEdge::Bottom);
  edge(ToolbarEdge::Left);
  edge(ToolbarEdge::Right);
  return out;
}

std::vector<int> fitToolbarItems(const std::vector<int>& wanted, int room, int gap) {
  std::vector<int> out(wanted.size(), 0);
  if (wanted.empty()) return out;
  int total = 0;
  for (const int w : wanted) total += juce::jmax(0, w);
  const int free = juce::jmax(0, room - gap * static_cast<int>(wanted.size() - 1));
  for (size_t i = 0; i < wanted.size(); ++i)
    out[i] = total <= free ? juce::jmax(0, wanted[i])
                           : static_cast<int>(static_cast<int64_t>(juce::jmax(0, wanted[i])) * free / juce::jmax(1, total));
  return out;
}

ToolbarEdge snapToolbar(juce::Point<int> pointer, juce::Rectangle<int> window, int threshold) {
  if (!window.expanded(threshold).contains(pointer)) return ToolbarEdge::Floating;
  const int top = std::abs(pointer.y - window.getY());
  const int bottom = std::abs(window.getBottom() - pointer.y);
  const int left = std::abs(pointer.x - window.getX());
  const int right = std::abs(window.getRight() - pointer.x);
  const int nearest = std::min({top, bottom, left, right});
  if (nearest > threshold) return ToolbarEdge::Floating;
  // Ties go to the rows: a corner docks at the top or bottom.
  if (nearest == top) return ToolbarEdge::Top;
  if (nearest == bottom) return ToolbarEdge::Bottom;
  return nearest == left ? ToolbarEdge::Left : ToolbarEdge::Right;
}

juce::Rectangle<int> keepOnScreen(juce::Rectangle<int> bounds, const std::vector<juce::Rectangle<int>>& screens) {
  if (screens.empty()) return bounds;
  const juce::Rectangle<int>* best = &screens.front();
  int bestArea = 0;
  for (const auto& s : screens) {
    const auto overlap = s.getIntersection(bounds);
    const int area = overlap.getWidth() * overlap.getHeight();
    if (area > bestArea) {
      bestArea = area;
      best = &s;
    }
  }
  const auto r = bounds.withSize(juce::jmin(bounds.getWidth(), best->getWidth()),
                                 juce::jmin(bounds.getHeight(), best->getHeight()));
  return r.constrainedWithin(*best);
}

juce::Rectangle<int> floatingToolbarSize(const std::vector<int>& widths) {
  int total = 0;
  for (const int w : widths) total += juce::jmax(0, w) + 4;
  // About as wide as the rows are tall in all, so the grid comes out square;
  // at least the widest item.
  int widest = 0;
  for (const int w : widths) widest = juce::jmax(widest, w + 4);
  const int width = juce::jlimit(juce::jmax(140, widest + 8), 520,
                                 static_cast<int>(std::sqrt(static_cast<double>(total) * kToolbarRowHeight) * 1.3) + 8);
  // Rows as the grid fills them, item by item.
  int rows = 1, x = 0;
  for (const int w : widths) {
    const int need = juce::jmax(0, w) + 4;
    if (x > 0 && x + need > width - 8) {
      ++rows;
      x = 0;
    }
    x += need;
  }
  return {0, 0, width, kToolbarFloatTitle + 10 + rows * kToolbarRowHeight};
}

// ---------------------------------------------------------------- MIDI lights

MidiLights::MidiLights(MasterpieceProcessor& p) : proc_(p) {
  seenIn_ = proc_.midiInCount();
  seenOut_ = proc_.midiOutCount();
  setTooltip(TRANS("MIDI in and out: each light blinks on a message. Click for the MIDI settings"));
  setMouseCursor(juce::MouseCursor::PointingHandCursor);
  startTimerHz(30);
}

MidiLights::~MidiLights() { stopTimer(); }

void MidiLights::timerCallback() {
  const auto in = proc_.midiInCount(), out = proc_.midiOutCount();
  const int wasIn = litIn_, wasOut = litOut_;
  if (in != seenIn_) litIn_ = 3;
  else if (litIn_ > 0) --litIn_;
  if (out != seenOut_) litOut_ = 3;
  else if (litOut_ > 0) --litOut_;
  seenIn_ = in;
  seenOut_ = out;
  if ((wasIn > 0) != (litIn_ > 0) || (wasOut > 0) != (litOut_ > 0)) repaint();
}

void MidiLights::paint(juce::Graphics& g) {
  auto r = getLocalBounds().toFloat().reduced(2.0f);
  const float d = juce::jmin(10.0f, r.getHeight() * 0.45f);
  g.setFont(juce::Font(juce::FontOptions(juce::jmin(11.0f, r.getHeight() * 0.4f))));
  const auto row = [&](juce::Rectangle<float> line, bool lit, juce::Colour on, const juce::String& text) {
    const auto dot = line.removeFromLeft(d + 4.0f).withSizeKeepingCentre(d, d);
    g.setColour(lit ? on : juce::Colour(0xff3a3e46));
    g.fillEllipse(dot);
    g.setColour(juce::Colour(0xffb9c2d0));
    g.drawText(text, line, juce::Justification::centredLeft, false);
  };
  auto top = r.removeFromTop(r.getHeight() / 2.0f);
  row(top, litIn_ > 0, juce::Colour(0xff6fe06f), TRANS("In"));
  row(r, litOut_ > 0, juce::Colour(0xffe0b04f), TRANS("Out"));
}

void MidiLights::mouseUp(const juce::MouseEvent& e) {
  if (onClick && getLocalBounds().contains(e.getPosition())) onClick();
}

// ---------------------------------------------------------------- toolbar

namespace {

// The release tail control reaches the processor once it has one (#1747).
template <typename P>
concept HasReleaseTail = requires(P& p) {
  p.releaseTailMs();
  p.setReleaseTailMs(0);
};

class Row final : public juce::Component {
public:
  void add(std::unique_ptr<juce::Component> c, int width) {
    addAndMakeVisible(*c);
    parts_.push_back({std::move(c), width});
  }
  int width() const {
    int w = 0;
    for (const auto& p : parts_) w += p.second;
    return w;
  }
  void resized() override {
    auto r = getLocalBounds();
    const int total = juce::jmax(1, width());
    for (auto& p : parts_) {
      const int w = vertical_ ? r.getWidth() * p.second / total : p.second;
      p.first->setBounds(r.removeFromLeft(w).reduced(1));
    }
  }
  bool vertical_ = false;
  std::vector<std::pair<std::unique_ptr<juce::Component>, int>> parts_;
};

// The toolbars' look: the band's buttons, and the generals as round
// pistons, as on a console.
class ToolbarLook final : public juce::LookAndFeel_V4 {
public:
  void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& bg, bool over,
                            bool down) override {
    const auto r = b.getLocalBounds().toFloat().reduced(1.5f);
    if (!static_cast<bool>(b.getProperties()["piston"])) {
      // Lit from above: lighter at the top, a fine highlight under the rim.
      auto base = bg.interpolatedWith(juce::Colour(0xff3a3f48), 0.5f);
      if (over) base = base.brighter(0.15f);
      if (down) base = base.darker(0.3f);
      g.setGradientFill(juce::ColourGradient(base.brighter(0.2f), 0.0f, r.getY(), base.darker(0.25f), 0.0f,
                                             r.getBottom(), false));
      g.fillRoundedRectangle(r, 4.0f);
      g.setColour(juce::Colour(0xff0a0b0d));
      g.drawRoundedRectangle(r, 4.0f, 1.0f);
      g.setColour(juce::Colours::white.withAlpha(down ? 0.04f : 0.10f));
      g.drawLine(r.getX() + 4.0f, r.getY() + 1.5f, r.getRight() - 4.0f, r.getY() + 1.5f, 1.0f);
      return;
    }
    const float d = juce::jmin(r.getWidth(), r.getHeight());
    const auto c = r.withSizeKeepingCentre(d, d);
    auto base = juce::Colour(0xff3a3f48);
    if (over) base = base.brighter(0.2f);
    if (down) base = base.darker(0.3f);
    g.setGradientFill(juce::ColourGradient(base.brighter(0.25f), c.getCentreX(), c.getY(), base.darker(0.35f),
                                           c.getCentreX(), c.getBottom(), false));
    g.fillEllipse(c);
    g.setColour(juce::Colour(0xff0a0b0d));
    g.drawEllipse(c, 1.0f);
    g.setColour(juce::Colours::white.withAlpha(0.12f));
    g.drawEllipse(c.reduced(1.5f), 1.0f);
  }
};

std::unique_ptr<juce::TextButton> button(const juce::String& text, const juce::String& tip,
                                         std::function<void()> click) {
  auto b = std::make_unique<juce::TextButton>(text);
  b->setTooltip(tip);
  b->onClick = std::move(click);
  return b;
}

std::unique_ptr<juce::Label> readout() {
  auto l = std::make_unique<juce::Label>();
  l->setJustificationType(juce::Justification::centred);
  l->setColour(juce::Label::textColourId, juce::Colour(0xffb9c2d0));
  l->setMinimumHorizontalScale(0.6f);
  return l;
}

juce::String minutes(double seconds) {
  const int s = juce::jmax(0, static_cast<int>(seconds));
  return juce::String(s / 60) + ":" + juce::String(s % 60).paddedLeft('0', 2);
}

const juce::Colour kAlarm(0xffe05a4f);
const juce::Colour kText(0xffb9c2d0);

// The release tail control, once the processor has one (#1747). False in a
// build without it.
template <typename P>
bool makeReleaseTail(P& proc, Toolbar::Item& item) {
  if constexpr (HasReleaseTail<P>) {
    static const int kMs[] = {0, 50, 100, 200, 300, 500, 750, 1000, 1500, 2000, 3000};
    auto c = std::make_unique<juce::ComboBox>();
    c->addItem(TRANS("Tail max"), 1);
    for (int i = 1; i < static_cast<int>(std::size(kMs)); ++i)
      c->addItem(TRANS("Tail %1 ms").replace("%1", juce::String(kMs[i])), i + 1);
    c->setTooltip(TRANS("Each release fades to silence over this length while the organ plays"));
    auto* raw = c.get();
    c->onChange = [raw, &proc] {
      const int i = raw->getSelectedId() - 1;
      if (i >= 0 && i < static_cast<int>(std::size(kMs))) {
        proc.setReleaseTailMs(kMs[i]);
        proc.markSettingsDirty();
      }
    };
    item.refresh = [raw, &proc] {
      int id = 1;
      for (int i = 0; i < static_cast<int>(std::size(kMs)); ++i)
        if (kMs[i] == proc.releaseTailMs()) id = i + 1;
      if (raw->getSelectedId() != id) raw->setSelectedId(id, juce::dontSendNotification);
    };
    item.component = std::move(c);
    item.width = 120;
    return true;
  } else {
    (void)proc;
    (void)item;
    return false;
  }
}

}  // namespace

Toolbar::Toolbar(MasterpieceProcessor& p, ToolbarActions& actions)
    : proc_(p), actions_(actions), look_(std::make_unique<ToolbarLook>()) {
  setLookAndFeel(look_.get());
  startTimerHz(4);
}

Toolbar::~Toolbar() {
  stopTimer();
  setLookAndFeel(nullptr);
}

void Toolbar::configure(const ToolbarConfig& config) {
  if (configured_ && config == config_) return;
  const bool rebuild = !configured_ || config.items != config_.items;
  config_ = config;
  configured_ = true;
  if (rebuild) {
    items_.clear();
    for (const auto& key : config_.items) {
      auto item = makeItem(key);
      if (item.component == nullptr) continue;
      addAndMakeVisible(*item.component);
      items_.push_back(std::move(item));
    }
  }
  for (auto& i : items_)
    if (auto* row = dynamic_cast<Row*>(i.component.get())) row->vertical_ = vertical();
  timerCallback();
  resized();
}

void Toolbar::paint(juce::Graphics& g) {
  // The band's colour, a short groove at the end of each like the band's
  // own, and a line toward the console.
  g.fillAll(juce::Colour(0xff15171c));
  if (!floating()) {
    const auto h = static_cast<float>(getHeight()), w = static_cast<float>(getWidth());
    if (vertical()) {
      g.setColour(juce::Colour(0xff0a0b0d));
      g.fillRect(w * 0.2f, h - 2.0f, w * 0.6f, 1.0f);
      g.setColour(juce::Colour(0xff4a4e56));
      g.fillRect(w * 0.2f, h - 1.0f, w * 0.6f, 1.0f);
    } else {
      g.setColour(juce::Colour(0xff0a0b0d));
      g.fillRect(w - 2.0f, h * 0.25f, 1.0f, h * 0.5f);
      g.setColour(juce::Colour(0xff4a4e56));
      g.fillRect(w - 1.0f, h * 0.25f, 1.0f, h * 0.5f);
    }
  }
  g.setColour(juce::Colour(0xff2c3038));
  switch (config_.edge) {
    case ToolbarEdge::Top: g.fillRect(getLocalBounds().removeFromBottom(1)); break;
    case ToolbarEdge::Bottom: g.fillRect(getLocalBounds().removeFromTop(1)); break;
    case ToolbarEdge::Left: g.fillRect(getLocalBounds().removeFromRight(1)); break;
    case ToolbarEdge::Right: g.fillRect(getLocalBounds().removeFromLeft(1)); break;
    case ToolbarEdge::Floating: break;
  }
  // The grip: rows of dots it is dragged by.
  const auto gr = grip().toFloat();
  g.setColour(juce::Colour(dragging_ ? 0xff9be89b : 0xff5a616d));
  const bool across = vertical() || floating();
  for (float a = 4.0f; a < (across ? gr.getWidth() : gr.getHeight()) - 3.0f; a += 4.0f)
    for (float b = 2.0f; b <= 6.0f; b += 4.0f) {
      const float x = across ? gr.getX() + a : gr.getX() + b;
      const float y = across ? gr.getY() + b : gr.getY() + a;
      g.fillEllipse(x - 1.0f, y - 1.0f, 2.0f, 2.0f);
    }
}

juce::Rectangle<int> Toolbar::grip() const {
  auto r = getLocalBounds();
  return vertical() || floating() ? r.removeFromTop(8) : r.removeFromLeft(10);
}

std::vector<int> Toolbar::itemWidths() const {
  std::vector<int> out;
  for (const auto& i : items_) out.push_back(i.width);
  return out;
}

ToolbarFit Toolbar::fit() const {
  ToolbarFit f;
  f.edge = config_.edge;
  const int n = static_cast<int>(items_.size());
  if (vertical()) {
    int widest = 0;
    for (const auto& i : items_) widest = juce::jmax(widest, i.width);
    f.depth = juce::jlimit(72, kToolbarColumnWidth, widest + 6);
    f.length = 4 + 8 + n * (kToolbarItemHeight + 2) + 4;
  } else {
    int sum = 0;
    for (const auto& i : items_) sum += i.width;
    f.length = 3 + 10 + sum + 6 * juce::jmax(0, n - 1) + 3 + 8;
    f.depth = kToolbarRowHeight;
  }
  return f;
}

void Toolbar::mouseDown(const juce::MouseEvent& e) {
  dragging_ = grip().contains(e.getPosition());
  if (dragging_) repaint();
}

void Toolbar::mouseDrag(const juce::MouseEvent& e) {
  if (dragging_ && onGripDrag) onGripDrag(*this, e.getScreenPosition());
}

void Toolbar::mouseUp(const juce::MouseEvent& e) {
  if (!dragging_) return;
  dragging_ = false;
  repaint();
  // Only a real drag moves it; a click on the grip leaves it where it is.
  if (e.mouseWasDraggedSinceMouseDown() && onGripDrop) onGripDrop(*this, e.getScreenPosition());
}

void Toolbar::resized() {
  auto r = getLocalBounds().reduced(3, 2);
  if (floating()) {
    // A grid: the items wrap into as many rows as the window needs.
    r.removeFromTop(8);
    juce::FlexBox box;
    box.flexWrap = juce::FlexBox::Wrap::wrap;
    box.flexDirection = juce::FlexBox::Direction::row;
    box.justifyContent = juce::FlexBox::JustifyContent::flexStart;
    box.alignContent = juce::FlexBox::AlignContent::flexStart;
    for (auto& i : items_)
      box.items.add(juce::FlexItem(*i.component)
                        .withWidth(static_cast<float>(i.width))
                        .withHeight(static_cast<float>(kToolbarRowHeight - 4))
                        .withMargin(juce::FlexItem::Margin(2.0f)));
    box.performLayout(r);
    return;
  }
  if (vertical()) {
    r.removeFromTop(8);
    for (auto& i : items_) {
      i.component->setBounds(r.removeFromTop(kToolbarItemHeight));
      r.removeFromTop(2);
    }
    return;
  }
  // The items share the row's whole width, each by its own width: they
  // keep their widths, and shrink together on a narrow window.
  std::vector<int> wanted;
  for (const auto& i : items_) wanted.push_back(i.width);
  r.removeFromLeft(10);
  const auto widths = fitToolbarItems(wanted, r.getWidth(), 6);
  for (size_t n = 0; n < items_.size(); ++n) {
    items_[n].component->setBounds(r.removeFromLeft(widths[n]));
    r.removeFromLeft(6);
  }
}

void Toolbar::timerCallback() {
  for (auto& i : items_)
    if (i.refresh) i.refresh();
}

Toolbar::Item Toolbar::makeItem(const std::string& key) {
  Item item;
  item.key = key;
  auto& proc = proc_;
  auto& act = actions_;

  if (key == "load") {
    auto l = readout();
    l->setTooltip(TRANS("The slowest audio block of the last moment, as a share of its time. "
                        "From 100% the audio breaks up"));
    auto* raw = l.get();
    item.refresh = [raw, &proc] {
      const int permille = proc.takeMeterLoad();
      raw->setText(TRANS("Load %1%").replace("%1", juce::String(permille / 10)), juce::dontSendNotification);
      raw->setColour(juce::Label::textColourId, permille >= 900 ? kAlarm : kText);
    };
    item.component = std::move(l);
    item.width = 84;
  } else if (key == "voices") {
    auto l = readout();
    l->setTooltip(TRANS("Voices sounding, and the voice limit. Red at the limit"));
    auto* raw = l.get();
    item.refresh = [raw, &proc] {
      const int n = proc.voiceStats().activeVoices;
      const int limit = proc.polyphonyLimit();
      raw->setText(TRANS("Voices %1 / %2").replace("%1", juce::String(n)).replace("%2", juce::String(limit)),
                   juce::dontSendNotification);
      raw->setColour(juce::Label::textColourId, limit > 0 && n >= limit ? kAlarm : kText);
    };
    item.component = std::move(l);
    item.width = 132;
  } else if (key == "late") {
    auto l = readout();
    l->setTooltip(TRANS("Audio blocks that came late since the organ was loaded. Each one is a gap "
                        "in the sound"));
    auto* raw = l.get();
    item.refresh = [raw, &proc] {
      const auto late = proc.lateBlocksTotal();
      raw->setText(TRANS("Late %1").replace("%1", juce::String(late)), juce::dontSendNotification);
      raw->setColour(juce::Label::textColourId, late > 0 ? kAlarm : kText);
    };
    item.component = std::move(l);
    item.width = 72;
  } else if (key == "memory") {
    auto l = readout();
    l->setTooltip(TRANS("Memory the system has free for more samples"));
    auto* raw = l.get();
    item.refresh = [raw] {
      const auto bytes = availableMemoryBytes();
      raw->setText(bytes < 0 ? juce::String()
                             : TRANS("Free %1 GB").replace("%1", juce::String(static_cast<double>(bytes) / (1 << 30), 1)),
                   juce::dontSendNotification);
      raw->setColour(juce::Label::textColourId, bytes >= 0 && bytes < (int64_t{1} << 30) ? kAlarm : kText);
    };
    item.component = std::move(l);
    item.width = 92;
  } else if (key == "releasetail") {
    if (!makeReleaseTail(proc, item)) return item;  // not in this build
  } else if (key == "lights") {
    auto m = std::make_unique<MidiLights>(proc);
    m->onClick = [&act] {
      if (act.settings) act.settings(TRANS("MIDI"));
    };
    item.component = std::move(m);
    item.width = 50;
  } else if (key == "notesoff") {
    item.component = button(TRANS("All notes off"), TRANS("Lets go of every key and silences what sounds"),
                            [&proc] { proc.releaseAllKeys(); });
    item.width = 96;
  } else if (key == "midisettings") {
    item.component = button(TRANS("MIDI settings"), TRANS("Settings > MIDI"), [&act] {
      if (act.settings) act.settings(TRANS("MIDI"));
    });
    item.width = 100;
  } else if (key == "levels") {
    auto row = std::make_unique<Row>();
    row->add(button(TRANS("Level -"), TRANS("The memory level below"), [&proc] { proc.chooseGeneralLevel(-1); }),
             64);
    row->add(button(TRANS("Level +"), TRANS("The memory level above"), [&proc] { proc.chooseGeneralLevel(1); }),
             64);
    item.width = row->width();
    item.component = std::move(row);
  } else if (key == "generals") {
    auto row = std::make_unique<Row>();
    const int count = juce::jmin(10, proc.playerCombinations().generalCount());
    for (int n = 1; n <= count; ++n)
      auto b = button(juce::String(n), TRANS("General %1").replace("%1", juce::String(n)),
                      [&proc, n] { proc.pressGeneral(n); });
      b->getProperties().set("piston", true);
      row->add(std::move(b), 28);
    if (count == 0) return item;
    item.width = row->width();
    item.component = std::move(row);
  } else if (key == "set") {
    auto b = button(TRANS("Set"), TRANS("Set: the next piston pressed stores what is drawn"), [&act] {
      if (act.set) act.set();
    });
    b->setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xffb0402c));
    auto* raw = b.get();
    item.refresh = [raw, &proc] { raw->setToggleState(proc.captureMode(), juce::dontSendNotification); };
    item.component = std::move(b);
    item.width = 52;
  } else if (key == "cancel") {
    item.component = button(TRANS("Cancel"), TRANS("General cancel: every stop off"),
                            [&proc] { proc.pressGeneralCancel(); });
    item.width = 64;
  } else if (key == "prevnext") {
    auto row = std::make_unique<Row>();
    row->add(button("<", TRANS("The sequencer's previous frame"), [&proc] { proc.stepperPrev(); }), 30);
    row->add(button(">", TRANS("The sequencer's next frame"), [&proc] { proc.stepperNext(); }), 30);
    item.width = row->width();
    item.component = std::move(row);
  } else if (key == "crescendo") {
    auto l = readout();
    l->setTooltip(TRANS("The crescendo's step"));
    auto* raw = l.get();
    item.refresh = [raw, &proc] {
      const int step = proc.playerCrescendoStep();
      raw->setText(step < 0 ? juce::String() : TRANS("Crescendo %1").replace("%1", juce::String(step)),
                   juce::dontSendNotification);
    };
    item.component = std::move(l);
    item.width = 96;
  } else if (key == "transpose") {
    auto row = std::make_unique<Row>();
    row->add(button("-", TRANS("Transpose a semitone down"), [&proc] { proc.setTranspose(proc.transpose() - 1); }),
             26);
    auto l = readout();
    auto* raw = l.get();
    row->add(std::move(l), 64);
    row->add(button("+", TRANS("Transpose a semitone up"), [&proc] { proc.setTranspose(proc.transpose() + 1); }),
             26);
    raw->setTooltip(TRANS("Transpose"));
    item.refresh = [raw, &proc] {
      const int t = proc.transpose();
      const auto n = (t > 0 ? "+" : "") + juce::String(t);
      // Beside the console, in a column, the number alone fits.
      raw->setText(raw->getWidth() < 90 ? n : TRANS("Transpose %1").replace("%1", n), juce::dontSendNotification);
    };
    item.width = row->width();
    item.component = std::move(row);
  } else if (key == "temperament") {
    auto b = std::make_unique<juce::TextButton>();
    b->setTooltip(TRANS("Temperament, pitch and transposer for this organ"));
    auto* raw = b.get();
    b->onClick = [raw, &act] {
      if (act.tuning) act.tuning(*raw);
    };
    item.refresh = [raw, &proc] {
      const juce::String name(proc.temperamentName());
      if (raw->getButtonText() != name) raw->setButtonText(name);
    };
    item.component = std::move(b);
    item.width = 110;
  } else if (key == "recmidi") {
    auto b = button(TRANS("Record"), TRANS("Records what is played, as MIDI"), [&proc] {
      auto& r = proc.recorder();
      if (r.isRecording()) r.stopRecording();
      else r.startRecording();
    });
    b->setColour(juce::TextButton::buttonOnColourId, kAlarm);
    auto* raw = b.get();
    item.refresh = [raw, &proc] { raw->setToggleState(proc.recorder().isRecording(), juce::dontSendNotification); };
    item.component = std::move(b);
    item.width = 64;
  } else if (key == "play") {
    auto b = button(TRANS("Play"), TRANS("Plays the take back on the organ"), [&proc] { proc.recorder().startPlayback(); });
    b->setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff3f7f4f));
    auto* raw = b.get();
    item.refresh = [raw, &proc] { raw->setToggleState(proc.recorder().isPlaying(), juce::dontSendNotification); };
    item.component = std::move(b);
    item.width = 52;
  } else if (key == "stop") {
    item.component = button(TRANS("Stop"), TRANS("Stops recording and playing"), [&proc] {
      proc.recorder().stopRecording();
      proc.recorder().stopPlayback();
      if (proc.audioRecorder().isRecording()) proc.audioRecorder().stop();
    });
    item.width = 52;
  } else if (key == "recaudio") {
    auto b = button(TRANS("Record audio"), TRANS("Records the organ's sound to a file"), [&proc] {
      if (proc.audioRecorder().isRecording()) proc.audioRecorder().stop();
      else proc.startAudioRecording();
    });
    b->setColour(juce::TextButton::buttonOnColourId, kAlarm);
    auto* raw = b.get();
    item.refresh = [raw, &proc] {
      raw->setToggleState(proc.audioRecorder().isRecording(), juce::dontSendNotification);
    };
    item.component = std::move(b);
    item.width = 96;
  } else if (key == "rectime") {
    auto l = readout();
    l->setTooltip(TRANS("The length of the recording, or where the playback is"));
    auto* raw = l.get();
    item.refresh = [raw, &proc] {
      double s = 0.0;
      if (proc.audioRecorder().isRecording()) s = proc.audioRecorder().secondsRecorded();
      else if (proc.recorder().isRecording() || proc.recorder().isPlaying()) s = proc.recorder().positionSeconds();
      raw->setText(minutes(s), juce::dontSendNotification);
    };
    item.component = std::move(l);
    item.width = 52;
  } else if (key == "recorderwindow") {
    item.component = button(TRANS("Recorder..."), TRANS("The recorder window"), [&act] {
      if (act.recorder) act.recorder();
    });
    item.width = 84;
  } else if (key == "open") {
    item.component = button(TRANS("Open organ"), TRANS("Opens an organ"), [&act] {
      if (act.openOrgan) act.openOrgan();
    });
    item.width = 90;
  } else if (key == "organsettings") {
    item.component = button(TRANS("Organ settings"), TRANS("This organ's settings"), [&act] {
      if (act.organSettings) act.organSettings({});
    });
    item.width = 104;
  } else if (key == "reverb") {
    item.component = button(TRANS("Reverb"), TRANS("Organ settings > Reverb"), [&act] {
      if (act.organSettings) act.organSettings(TRANS("Reverb"));
    });
    item.width = 64;
  }
  return item;
}

// ---------------------------------------------------------------- floating

ToolbarFloatWindow::ToolbarFloatWindow(Toolbar& bar, const juce::String& name,
                                       std::function<void(juce::Rectangle<int>)> onMoved, std::function<void()> onClose)
    : juce::DocumentWindow(name, juce::Colour(0xff1b1e24), juce::DocumentWindow::closeButton),
      onClose_(std::move(onClose)) {
  setUsingNativeTitleBar(false);
  setTitleBarHeight(kToolbarFloatTitle);
  setAlwaysOnTop(true);
  setResizable(true, false);
  setResizeLimits(80, kToolbarFloatTitle + kToolbarRowHeight, 1600, 1200);
  setContentNonOwned(&bar, false);
  // Reports from here on: building it is no move.
  onMoved_ = std::move(onMoved);
}

ToolbarFloatWindow::~ToolbarFloatWindow() { clearContentComponent(); }

void ToolbarFloatWindow::closeButtonPressed() {
  if (onClose_) onClose_();
}

void ToolbarFloatWindow::moved() {
  juce::DocumentWindow::moved();
  if (onMoved_) onMoved_(getBounds());
}

void ToolbarFloatWindow::resized() {
  juce::DocumentWindow::resized();
  if (onMoved_) onMoved_(getBounds());
}

void ToolbarDockHint::paint(juce::Graphics& g) {
  g.setColour(juce::Colour(0x559be89b));
  g.fillRect(getLocalBounds());
  g.setColour(juce::Colour(0xff9be89b));
  g.drawRect(getLocalBounds(), 2);
}

// ---------------------------------------------------------------- setup window

// The item list, which takes its own rows dropped on it.
class ToolbarSetupPanel::DropList final : public juce::ListBox, public juce::DragAndDropTarget {
public:
  DropList(ToolbarSetupPanel& owner) : juce::ListBox("items", &owner), owner_(owner) {}
  bool isInterestedInDragSource(const SourceDetails& d) override { return d.sourceComponent.get() == this; }
  void itemDropped(const SourceDetails& d) override {
    const int from = static_cast<int>(d.description);
    const auto local = d.localPosition.toInt();
    int to = getInsertionIndexForPosition(local.x, local.y);
    if (to > from) --to;
    owner_.moveItem(from, to);
  }

private:
  ToolbarSetupPanel& owner_;
};

ToolbarSetupPanel::ToolbarSetupPanel(ToolbarSetup setup, std::function<void(const ToolbarSetup&)> apply)
    : setup_(std::move(setup)), apply_(std::move(apply)) {
  addAndMakeVisible(barChoice_);
  const auto& catalog = toolbarCatalog();
  for (size_t i = 0; i < catalog.size(); ++i) barChoice_.addItem(juce::translate(catalog[i].name), static_cast<int>(i) + 1);
  barChoice_.onChange = [this] { showBar(barChoice_.getSelectedId() - 1); };
  barChoice_.setTitle(TRANS("Toolbar"));

  addAndMakeVisible(shown_);
  shown_.onClick = [this] {
    setup_.bars[static_cast<size_t>(bar_)].shown = shown_.getToggleState();
    changed();
  };
  addAndMakeVisible(edgeLabel_);
  edgeLabel_.setText(TRANS("Place"), juce::dontSendNotification);
  addAndMakeVisible(edge_);
  edge_.addItem(TRANS("Top"), 1);
  edge_.addItem(TRANS("Bottom"), 2);
  edge_.addItem(TRANS("Left"), 3);
  edge_.addItem(TRANS("Right"), 4);
  edge_.addItem(TRANS("Floating"), 5);
  edge_.setTitle(TRANS("Place"));
  edge_.onChange = [this] {
    setup_.bars[static_cast<size_t>(bar_)].edge = static_cast<ToolbarEdge>(edge_.getSelectedId() - 1);
    changed();
  };
  list_ = std::make_unique<DropList>(*this);
  addAndMakeVisible(*list_);
  list_->setRowHeight(26);
  list_->setTitle(TRANS("Items"));
  addAndMakeVisible(reset_);
  reset_.setTooltip(TRANS("This toolbar's items back to their first order"));
  reset_.onClick = [this] {
    auto& b = setup_.bars[static_cast<size_t>(bar_)];
    b.items = defaultToolbar(b.key).items;
    changed();
    list_->updateContent();
    list_->repaint();
  };
  addAndMakeVisible(hint_);
  hint_.setText(TRANS("Click the box to show or hide an item. Drag an item to change the order. "
                 "Drag a toolbar by its grip to an edge of the window, or away to float it."), juce::dontSendNotification);
  hint_.setColour(juce::Label::textColourId, juce::Colour(0xff9aa3b0));
  barChoice_.setSelectedId(1, juce::sendNotificationSync);
  setSize(420, 420);
}

void ToolbarSetupPanel::showBar(int index) {
  bar_ = juce::jlimit(0, static_cast<int>(setup_.bars.size()) - 1, index);
  const auto& b = setup_.bars[static_cast<size_t>(bar_)];
  shown_.setToggleState(b.shown, juce::dontSendNotification);
  edge_.setSelectedId(static_cast<int>(b.edge) + 1, juce::dontSendNotification);
  list_->updateContent();
  list_->repaint();
}

void ToolbarSetupPanel::changed() {
  if (apply_) apply_(setup_);
}

std::vector<std::pair<std::string, bool>> ToolbarSetupPanel::rows() const {
  std::vector<std::pair<std::string, bool>> out;
  const auto& b = setup_.bars[static_cast<size_t>(bar_)];
  for (const auto& i : b.items) out.push_back({i, true});
  if (const auto* info = findToolbar(b.key))
    for (const auto& i : info->items)
      if (std::find(b.items.begin(), b.items.end(), i) == b.items.end()) out.push_back({i, false});
  return out;
}

int ToolbarSetupPanel::getNumRows() { return static_cast<int>(rows().size()); }

void ToolbarSetupPanel::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) {
  const auto r = rows();
  if (row < 0 || row >= static_cast<int>(r.size())) return;
  if (selected) g.fillAll(juce::Colour(0xff2c3340));
  const auto box = juce::Rectangle<float>(6.0f, (height - 14) / 2.0f, 14.0f, 14.0f);
  g.setColour(juce::Colour(0xff9aa3b0));
  g.drawRoundedRectangle(box, 2.0f, 1.2f);
  if (r[static_cast<size_t>(row)].second) {
    g.setColour(juce::Colour(0xff9be89b));
    g.fillRoundedRectangle(box.reduced(3.0f), 1.0f);
  }
  g.setColour(r[static_cast<size_t>(row)].second ? juce::Colours::white : juce::Colour(0xff8a919c));
  g.setFont(juce::Font(juce::FontOptions(14.0f)));
  g.drawText(toolbarItemName(r[static_cast<size_t>(row)].first), 28, 0, width - 32, height,
             juce::Justification::centredLeft);
}

void ToolbarSetupPanel::listBoxItemClicked(int row, const juce::MouseEvent& e) {
  const auto r = rows();
  // The box at the left shows or hides the item; the rest of the row is the
  // handle it is dragged by.
  if (row < 0 || row >= static_cast<int>(r.size()) || e.x > 26) return;
  auto& items = setup_.bars[static_cast<size_t>(bar_)].items;
  const auto& [key, on] = r[static_cast<size_t>(row)];
  if (on) items.erase(std::find(items.begin(), items.end(), key));
  else items.push_back(key);
  changed();
  list_->updateContent();
  list_->repaint();
}

juce::var ToolbarSetupPanel::getDragSourceDescription(const juce::SparseSet<int>& selected) {
  return selected.isEmpty() ? juce::var() : juce::var(selected[0]);
}

void ToolbarSetupPanel::moveItem(int from, int to) {
  auto r = rows();
  if (from < 0 || from >= static_cast<int>(r.size())) return;
  to = juce::jlimit(0, static_cast<int>(r.size()) - 1, to);
  if (from == to) return;
  auto moved = r[static_cast<size_t>(from)];
  r.erase(r.begin() + from);
  r.insert(r.begin() + to, moved);
  auto& items = setup_.bars[static_cast<size_t>(bar_)].items;
  items.clear();
  for (const auto& [key, on] : r)
    if (on) items.push_back(key);
  changed();
  list_->updateContent();
  list_->selectRow(to);
  list_->repaint();
}

void ToolbarSetupPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  barChoice_.setBounds(r.removeFromTop(28));
  r.removeFromTop(8);
  auto line = r.removeFromTop(26);
  shown_.setBounds(line.removeFromLeft(200));
  edge_.setBounds(line.removeFromRight(110));
  edgeLabel_.setBounds(line.removeFromRight(60));
  r.removeFromTop(8);
  auto bottom = r.removeFromBottom(28);
  reset_.setBounds(bottom.removeFromRight(90));
  r.removeFromBottom(6);
  hint_.setBounds(r.removeFromBottom(40));
  list_->setBounds(r);
}

}  // namespace mp::ui
