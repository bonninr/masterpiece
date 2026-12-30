#include "VoicePane.h"

#include "BlendPane.h"

#include <cmath>

namespace composite {

using namespace look;

namespace {

constexpr double kLevels = 12.0, kCents = 50.0;

bool black(int note) {
  switch (((note % 12) + 12) % 12) {
    case 1: case 3: case 6: case 8: case 10: return true;
    default: return false;
  }
}

juce::String nameOf(int note) {
  static const char* const kNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return juce::String(kNames[((note % 12) + 12) % 12]) + juce::String(note / 12 - 1);
}

// Where a key stands, in half naturals from a C: a sharp stands between its
// neighbours, and E and F, B and C have a whole natural between them.
int halvesAt(int note) {
  static constexpr int kAt[] = {0, 1, 2, 3, 4, 6, 7, 8, 9, 10, 11, 12};
  return note / 12 * 14 + kAt[((note % 12) + 12) % 12];
}

juce::String signedText(double v, int places) { return (v > 0 ? "+" : "") + juce::String(v, places); }

}  // namespace

double VoicePane::Quantity::of(const PipeTrim& t) const {
  return element == -2 ? t.levelDb : element == -1 ? t.cents : t.sound.get(static_cast<Element>(element));
}
void VoicePane::Quantity::put(PipeTrim& t, double v) const {
  if (element == -2) t.levelDb = v;
  else if (element == -1) t.cents = v;
  else t.sound.set(static_cast<Element>(element), v);
}
const std::vector<VoicePane::Quantity>& VoicePane::quantities() {
  static const std::vector<Quantity> all = [] {
    std::vector<Quantity> q{{"Level", " dB", -kLevels, kLevels, 0.1, -2}, {"Tuning", " ct", -kCents, kCents, 0.5, -1}};
    for (const ElementInfo& i : elements())
      if (i.played) q.push_back({i.name, juce::String(" ") + i.unit, i.lowest, i.highest, i.step, static_cast<int>(i.id)});
    return q;
  }();
  return all;
}

// One value for each key, drawn with the mouse; or the keys themselves, as
// they look on the console. The graphs' bars stand over their keys.
class VoicePane::Bars : public juce::Component {
 public:
  enum class What { Level, Tuning, Keys };
  Bars(VoicePane& p, What w) : pane(p), what(w) {
    setMouseCursor(w == What::Keys ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::CrosshairCursor);
  }

  int halves() const { return keys > 0 ? halvesAt(first + keys - 1) - halvesAt(first) + 2 : 2; }
  float half() const { return static_cast<float>(getWidth()) / static_cast<float>(halves()); }
  float middleOf(int key) const { return static_cast<float>(halvesAt(key) - halvesAt(first) + 1) * half(); }

  void paint(juce::Graphics& g) override {
    if (what == What::Keys) return paintKeys(g);
    const float w = half(), h = static_cast<float>(getHeight());
    g.fillAll(kRow);
    for (int key = first; key < first + keys; ++key)
      if (key == pane.key_ || black(key)) {
        g.setColour(key == pane.key_ ? kChosen : kBack.withAlpha(0.35f));
        g.fillRect(middleOf(key) - w * 0.5f, 0.0f, w, h);
      }
    const Quantity& q = quantity();
    const auto yOf = [&](double v) { return h * static_cast<float>((q.highest - v) / (q.highest - q.lowest)); };
    const float zero = juce::jlimit(0.0f, h - 1.0f, yOf(0.0));
    for (const float part : {0.25f, 0.5f, 0.75f}) {
      g.setColour(kLine);
      g.fillRect(0.0f, std::floor(h * part), static_cast<float>(getWidth()), 1.0f);
    }
    g.setColour(kDim);
    g.fillRect(0.0f, std::floor(zero), static_cast<float>(getWidth()), 1.0f);
    g.setColour(pane.recorded_.getToggleState() ? kDim : kAccent);
    for (int key = first; key < first + keys; ++key) {
      const PipeTrim t = pane.trimAt(key);
      const double v = juce::jlimit(q.lowest, q.highest, q.of(t));
      if (v == 0.0) continue;
      const float y = yOf(v);
      g.fillRect(middleOf(key) - w * 0.5f + 1.0f, std::min(y, zero), std::max(1.0f, w - 2.0f), std::max(2.0f, std::abs(y - zero)));
    }
    // The scale stays at the pane's edge as the strip slides.
    const int x = pane.view_.getViewPositionX() + 4;
    g.setColour(kDim);
    g.setFont(font(12.0f));
    const auto scale = [&](double part) { return signedText(q.highest - part * (q.highest - q.lowest), 0) + q.unit; };
    g.drawText(scale(0.25), x, juce::roundToInt(h * 0.25f) - 15, 90, 14, juce::Justification::centredLeft, false);
    g.drawText(scale(0.75), x, juce::roundToInt(h * 0.75f) + 2, 90, 14, juce::Justification::centredLeft, false);
    g.setFont(font(13.0f));
    g.drawText(q.name + " of each pipe", x, 3, 260, 16, juce::Justification::centredLeft, false);
  }

  void mouseDown(const juce::MouseEvent& e) override {
    last_ = at(e.x, e.y);
    from_ = e.y;
    if (last_ < 0) return;
    pane.grabKeyboardFocus();
    pane.choose(last_);
    if (what == What::Keys || pane.sounds_.getToggleState()) pane.press(last_);
  }
  // A click only chooses the key; a pull sets it, and every key the mouse
  // passes, on the line it draws.
  void mouseDrag(const juce::MouseEvent& e) override {
    const int key = at(e.x, e.y);
    if (key < 0) return;
    if (what != What::Keys) {
      if (!e.mouseWasDraggedSinceMouseDown()) return;
      const int way = std::abs(key - last_), to = key > last_ ? 1 : -1;
      for (int i = way == 0 ? 0 : 1; i <= way; ++i)
        pane.set(last_ + to * i, valueAt(way == 0 ? e.y : from_ + (e.y - from_) * i / way), graph());
      last_ = key;
      from_ = e.y;
    }
    pane.choose(key);
    if (what == What::Keys || pane.sounds_.getToggleState()) pane.press(key);
  }
  void mouseUp(const juce::MouseEvent&) override {
    if (!pane.hold_.getToggleState()) pane.press(-1);
  }
  void mouseDoubleClick(const juce::MouseEvent& e) override {
    if (const int key = at(e.x, e.y); what != What::Keys && key >= 0) pane.set(key, 0.0, graph());
  }

  // The key at a point: on the keyboard a sharp only where it is drawn.
  int at(int x, int y) const {
    if (keys <= 0) return -1;
    int nearest = -1;
    float far = 0;
    for (int key = first; key < first + keys; ++key) {
      if (what == What::Keys && black(key)) {
        if (sharpBox(key).contains(static_cast<float>(x), static_cast<float>(y))) return key;
        continue;
      }
      const float d = std::abs(static_cast<float>(x) - middleOf(key));
      if (nearest < 0 || d < far) nearest = key, far = d;
    }
    return nearest;
  }

  VoicePane& pane;
  const What what;
  int first = 36, keys = 61;

 private:
  juce::Rectangle<float> naturalBox(int key) const {
    const float w = 2.0f * half();
    return {middleOf(key) - half(), 0.0f, w, static_cast<float>(getHeight())};
  }
  juce::Rectangle<float> sharpBox(int key) const {
    const float w = half() * (pane.pedal_ ? 1.2f : 1.15f);
    return {middleOf(key) - w * 0.5f, 0.0f, w, static_cast<float>(getHeight()) * (pane.pedal_ ? 0.46f : 0.60f)};
  }

  void paintKeys(juce::Graphics& g) {
    if (pane.pedal_) {
      g.fillAll(juce::Colour(0xff5a2a18));
      g.setGradientFill(juce::ColourGradient(juce::Colour(0x70000000), 0.0f, 0.0f, juce::Colour(0x10000000), 0.0f, static_cast<float>(getHeight()) * 0.5f, false));
      g.fillRect(getLocalBounds());
    } else {
      g.fillAll(juce::Colour(0xff0d0a08));
    }
    const auto clip = g.getClipBounds().toFloat();
    for (const bool sharps : {false, true})
      for (int key = first; key < first + keys; ++key) {
        if (black(key) != sharps) continue;
        const auto box = sharps ? sharpBox(key) : naturalBox(key);
        if (!box.intersects(clip)) continue;
        const bool down = key == pane.down_;
        const juce::Image& art = pane.keyArt(key, sharps, juce::roundToInt(box.getWidth()), juce::roundToInt(box.getHeight()), down);
        if (art.isValid()) g.drawImage(art, box);
        if (key == pane.key_ || down) {
          g.setColour((down ? kAccent : juce::Colour(0xff5aa0e0)).withAlpha(0.45f));
          g.fillRect(box.reduced(pane.pedal_ && !sharps ? box.getWidth() * 0.1f : 1.0f, 0.0f));
        }
        if (pane.names_.getToggleState()) paintName(g, key, box, sharps);
      }
  }

  // A C with its octave, the others by letter; ivory letters on a sharp.
  void paintName(juce::Graphics& g, int key, juce::Rectangle<float> box, bool sharp) const {
    const juce::String all = nameOf(key), letter = all.upToLastOccurrenceOf(juce::String(key / 12 - 1), false, false);
    const juce::String text = key % 12 == 0 || key == pane.key_ ? all : letter;
    const float height = juce::jlimit(8.0f, 13.0f, box.getWidth() * (sharp ? 0.62f : 0.55f));
    const auto line = juce::Rectangle<float>(box.getWidth() + 14.0f, height + 3.0f).withCentre({box.getCentreX(), box.getBottom() - height});
    g.setFont(font(height, key % 12 == 0 || key == pane.key_));
    if (sharp || pane.pedal_) {
      g.setColour(juce::Colours::black.withAlpha(0.7f));
      g.drawText(text, line.translated(0.7f, 0.9f), juce::Justification::centred, false);
      g.setColour(juce::Colour(0xfff6ecd4));
    } else {
      g.setColour(juce::Colour(0xff2a221a));
    }
    g.drawText(text, line, juce::Justification::centred, false);
  }

  double valueAt(double y) const {
    const Quantity& q = quantity();
    const double v = q.highest - juce::jlimit(0.0, 1.0, y / std::max(1, getHeight())) * (q.highest - q.lowest);
    return juce::jlimit(q.lowest, q.highest, std::round(v / q.step) * q.step);
  }
  int graph() const { return what == What::Tuning ? 1 : 0; }
  const Quantity& quantity() const { return pane.shownIn(graph()); }
  int last_ = -1;
  double from_ = 0;
};

VoicePane::VoicePane(Workshop& w, Player& player) : shop_(w), player_(player) {
  levels_ = std::make_unique<Bars>(*this, Bars::What::Level);
  tunings_ = std::make_unique<Bars>(*this, Bars::What::Tuning);
  keys_ = std::make_unique<Bars>(*this, Bars::What::Keys);
  setWantsKeyboardFocus(true);
  listen_.setTooltip("Loads this stop alone in the player and plays a few notes. Samples in an archive come out to a folder first");
  listen_.onClick = [this] { listen(stop_); };
  reset_.setTooltip("Every pipe back to its rank's level and tuning");
  reset_.onClick = [this] {
    shop_.edit([this](Composite& c) {
      Stop* s = c.stop(stop_);
      bool any = false;
      for (size_t i = 0; s != nullptr && i < s->ranks.size(); ++i)
        if ((part_ < 0 || part_ == static_cast<int>(i)) && !s->ranks[i].pipes.empty()) {
          s->ranks[i].pipes.clear();
          any = true;
        }
      return any;
    });
  };
  recorded_.setTooltip("Plays the stop without the levels and tunings set here, to compare");
  recorded_.onClick = [this] {
    push();
    repaint();
  };
  hold_.setTooltip("The key goes on sounding while its level and tuning are set");
  hold_.onClick = [this] {
    if (!hold_.getToggleState()) press(-1);
  };
  sounds_.setTooltip("Plays each key the mouse passes in the two graphs");
  sounds_.setToggleState(true, juce::dontSendNotification);
  parts_.onChange = [this] {
    part_ = parts_.getSelectedItemIndex() - 1;
    whole_.setButtonText(part_ < 0 ? "Whole stop..." : "Whole rank...");
    choose(key_);
  };
  const auto slider = [this](juce::Slider& s, int graph) {
    juce::ComboBox& name = which_[graph];
    for (const Quantity& q : quantities()) name.addItem(q.name, name.getNumItems() + 1);
    name.setTooltip("What this slider and its graph set for each pipe");
    name.onChange = [this, graph, &name] { setGraph(graph, name.getSelectedItemIndex()); };
    s.setSliderStyle(juce::Slider::LinearHorizontal);
    s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 22);
    s.setDoubleClickReturnValue(true, 0.0);
    s.onValueChange = [this, &s, graph] { set(key_, s.getValue(), graph); };
    addAndMakeVisible(s);
    addAndMakeVisible(name);
  };
  slider(level_, 0);
  slider(tuning_, 1);
  whole_.setTooltip("Harmonics, release, tremulant, wind and touch of the whole rank, or of the stop when every rank is chosen");
  whole_.onClick = [this] {
    const Stop* s = stop();
    if (s == nullptr) return;
    SoundPanel::open(whole_, shop_, part_ < 0 ? str(s->name) : parts_.getText(), [id = stop_, part = part_](const Composite& c) -> const Sound* {
      const Stop* x = c.stop(id);
      if (x == nullptr || part >= static_cast<int>(x->ranks.size())) return nullptr;
      return part < 0 ? &x->sound : &x->ranks[static_cast<size_t>(part)].sound;
    }, "sound.v" + juce::String(stop_) + "." + juce::String(part_) + ".");
  };
  about_.setFont(font(15.0f, true));
  for (juce::Component* c : std::initializer_list<juce::Component*>{&listen_, &reset_, &recorded_, &hold_, &sounds_, &names_, &parts_, &whole_, &about_, &view_})
    addAndMakeVisible(c);
  names_.setTooltip("Writes the name of each note on its key");
  names_.setToggleState(true, juce::dontSendNotification);
  names_.onClick = [this] { keys_->repaint(); };
  for (Bars* b : {levels_.get(), tunings_.get(), keys_.get()}) strip_.addAndMakeVisible(*b);
  view_.setViewedComponent(&strip_, false);
  view_.setScrollBarsShown(false, true);
  view_.setScrollBarThickness(12);
  setGraph(0, 0);
  setGraph(1, 1);
  shop_.addChangeListener(this);
  refresh();
}

VoicePane::~VoicePane() { shop_.removeChangeListener(this); }

const Stop* VoicePane::stop() const { return shop_.composite().stop(stop_); }

bool VoicePane::loaded() const {
  const Voice* v = player_.heard();
  return stop_ != 0 && v != nullptr && v->stop == stop_;
}

std::vector<int> VoicePane::notesOf(const RankUse& u, int key) {
  std::vector<int> out;
  for (const NoteRange& r : u.ranges)
    if (key >= r.first && key < r.first + r.notes) out.push_back(key + r.shift);
  return out;
}

PipeTrim VoicePane::trimAt(int key) const {
  if (const Stop* s = stop())
    for (size_t i = 0; i < s->ranks.size(); ++i)
      if (part_ < 0 || part_ == static_cast<int>(i))
        for (const int note : notesOf(s->ranks[i], key))
          if (const auto it = s->ranks[i].pipes.find(note); it != s->ranks[i].pipes.end()) return it->second;
  return {};
}

void VoicePane::setGraph(int graph, int quantity) {
  if (quantity < 0 || quantity >= static_cast<int>(quantities().size())) return;
  graph_[graph] = quantity;
  which_[graph].setSelectedItemIndex(quantity, juce::dontSendNotification);
  const Quantity& q = quantities()[static_cast<size_t>(quantity)];
  juce::Slider& s = graph == 0 ? level_ : tuning_;
  // A new range moves the thumb, which is no edit.
  const auto change = std::exchange(s.onValueChange, nullptr);
  s.setRange(q.lowest, q.highest, q.element == -1 ? 0.1 : q.step);
  s.setTextValueSuffix(q.unit);
  s.setValue(q.of(trimAt(key_)), juce::dontSendNotification);
  s.onValueChange = change;
  choose(key_);
}

void VoicePane::set(int key, double value, int graph) {
  const Quantity& q = shownIn(graph);
  // One stroke over many keys is one step of undo.
  shop_.edit(
      [&](Composite& c) {
        Stop* s = c.stop(stop_);
        bool any = false;
        for (size_t i = 0; s != nullptr && i < s->ranks.size(); ++i) {
          if (part_ >= 0 && part_ != static_cast<int>(i)) continue;
          auto& pipes = s->ranks[i].pipes;
          for (const int note : notesOf(s->ranks[i], key)) {
            const auto it = pipes.find(note);
            const PipeTrim before = it != pipes.end() ? it->second : PipeTrim{};
            PipeTrim t = before;
            q.put(t, value);
            if (t == before) continue;
            any = true;
            if (t == PipeTrim{}) pipes.erase(note);
            else pipes[note] = t;
          }
        }
        return any;
      },
      "voice" + juce::String(stop_) + "q" + juce::String(graph_[graph]));
}

void VoicePane::listen(int id) {
  if (id == 0) return;
  press(-1);
  stop_ = id;
  refresh();
  shop_.audition(id, [this, self = juce::Component::SafePointer<VoicePane>(this)](const Voice& v) {
    if (self == nullptr) return;
    shop_.tell("Loading the voice");
    player_.hear(v, [this, self, absent = v.absent, samples = v.samples] {
      if (self == nullptr) return;
      seen_ = player_.keysPressed();
      push();
      juce::String text = "The voice is ready: play it here or from the keyboards";
      if (absent != 0) text << ". " << juce::String(absent) << " of its " << juce::String(samples) << " samples are not in the set";
      shop_.tell(text);
    });
  });
}

void VoicePane::push() {
  if (const Stop* s = stop(); s != nullptr && loaded()) player_.trim(shop_.composite(), shop_.shelf(), *s, recorded_.getToggleState());
}

void VoicePane::press(int key) {
  if (key == down_) return;
  if (down_ >= 0 && loaded()) player_.key(down_, false);
  down_ = key;
  if (down_ >= 0 && loaded()) player_.key(down_, true);
  keys_->repaint();
}

void VoicePane::choose(int key) {
  key_ = juce::jlimit(keys_->first, keys_->first + std::max(1, keys_->keys) - 1, key);
  const PipeTrim t = trimAt(key_);
  level_.setValue(shownIn(0).of(t), juce::dontSendNotification);
  tuning_.setValue(shownIn(1).of(t), juce::dontSendNotification);
  about_.setText("Key " + nameOf(key_) + " (" + juce::String(key_) + "):  " + shownIn(0).name.toLowerCase() + " " + signedText(shownIn(0).of(t), 1) + shownIn(0).unit + ",  " +
                     shownIn(1).name.toLowerCase() + " " + signedText(shownIn(1).of(t), 1) + shownIn(1).unit,
                 juce::dontSendNotification);
  levels_->repaint();
  tunings_->repaint();
  keys_->repaint();
  show(key_);
}

void VoicePane::show(int key) {
  const int x = juce::roundToInt(keys_->middleOf(key)), margin = juce::roundToInt(keys_->half() * 3.0f);
  const int left = view_.getViewPositionX(), wide = view_.getMaximumVisibleWidth();
  if (x - margin < left) view_.setViewPosition(std::max(0, x - margin), 0);
  else if (x + margin > left + wide) view_.setViewPosition(std::min(strip_.getWidth(), x + margin) - wide, 0);
}

const juce::Image& VoicePane::keyArt(int note, bool sharp, int w, int h, bool down) {
  const int variant = note % (sharp ? 2 : 3);
  auto [it, fresh] = keyArt_.try_emplace({pedal_, sharp, variant, w, h, down});
  if (fresh) {
    if (keyArt_.size() > 200) {  // sizes the pane has left behind
      keyArt_.clear();
      it = keyArt_.try_emplace({pedal_, sharp, variant, w, h, down}).first;
    }
    ConsoleKey k;
    k.note = note;
    k.pedal = pedal_;
    k.shape = sharp ? "Sharp" : "Natural";
    k.box = {0, 0, std::max(1, w), std::max(1, h)};
    it->second = art_.keyImage(k, down);
  }
  return it->second;
}

// The keys at a size to see and touch, wider where the pane has the room.
void VoicePane::layStrip() {
  const int wide = view_.getWidth(), least = juce::roundToInt(static_cast<float>(keys_->halves()) * (pedal_ ? 13.0f : 12.0f));
  const int w = std::max(wide, least), h = view_.getHeight() - (w > wide ? view_.getScrollBarThickness() : 0);
  strip_.setSize(w, std::max(0, h));
  auto r = strip_.getLocalBounds();
  const float natural = 2.0f * static_cast<float>(w) / static_cast<float>(keys_->halves());
  keys_->setBounds(r.removeFromBottom(std::min(r.getHeight() * 2 / 5, juce::jlimit(80, 140, juce::roundToInt(natural * 4.4f)))));
  r.removeFromBottom(6);
  levels_->setBounds(r.removeFromTop((r.getHeight() - 6) / 2));
  r.removeFromTop(6);
  tunings_->setBounds(r);
}

void VoicePane::changeListenerCallback(juce::ChangeBroadcaster*) { refresh(); }

void VoicePane::refresh() {
  const Selection& chosen = shop_.selection();
  if (chosen.kind == Selection::Kind::Stops && !chosen.stops.empty() && !chosen.has(stop_)) {
    press(-1);
    stop_ = chosen.stops.front();
  }
  const Stop* s = stop();
  if (s == nullptr) stop_ = 0;
  juce::String now = juce::String(stop_);
  if (s != nullptr) {
    now << str(s->name) << "/" << static_cast<int>(loaded());
    for (const RankUse& u : s->ranks) now << "," << u.source << "." << juce::String(u.rank) << static_cast<int>(u.off);
  }
  if (now != shown_) {
    shown_ = now;
    const int was = parts_.getSelectedItemIndex();
    const juce::String wasText = parts_.getText();
    parts_.clear(juce::dontSendNotification);
    parts_.addItem("Every rank of the stop", 1);
    int from = 128, to = -1;
    for (size_t i = 0; s != nullptr && i < s->ranks.size(); ++i) {
      const RankUse& u = s->ranks[i];
      const SourceOrgan* o = shop_.organ(u.source);
      const SourceRank* k = o != nullptr ? o->rank(u.rank) : nullptr;
      parts_.addItem((k != nullptr ? str(k->name) : "Rank " + juce::String(static_cast<int>(i) + 1)) + (u.off ? " (off)" : ""), static_cast<int>(i) + 2);
      for (const NoteRange& r : u.ranges) {
        from = std::min(from, r.first);
        to = std::max(to, r.first + r.notes - 1);
      }
    }
    parts_.setSelectedItemIndex(was > 0 && was < parts_.getNumItems() && parts_.getItemText(was) == wasText ? was : 0, juce::dontSendNotification);
    part_ = parts_.getSelectedItemIndex() - 1;
    whole_.setButtonText(part_ < 0 ? "Whole stop..." : "Whole rank...");
    for (Bars* b : {levels_.get(), tunings_.get(), keys_.get()}) {
      b->first = to >= from ? from : 36;
      b->keys = to >= from ? to - from + 1 : 0;
      b->repaint();
    }
    const Division* d = s != nullptr ? shop_.composite().division(s->division) : nullptr;
    pedal_ = d != nullptr && d->pedal;
    layStrip();
    listen_.setButtonText(loaded() ? "Load again" : "Load and play");
    for (juce::Component* c : std::initializer_list<juce::Component*>{&listen_, &reset_, &recorded_, &hold_, &sounds_, &names_, &parts_, &whole_, &which_[0], &which_[1], &level_, &tuning_})
      c->setEnabled(s != nullptr);
    repaint();
  }
  choose(key_);
  push();
}

void VoicePane::visibilityChanged() {
  if (isVisible()) {
    startTimer(60);
    refresh();
  } else {
    stopTimer();
    press(-1);
  }
}

void VoicePane::timerCallback() {
  const juce::uint32 n = player_.keysPressed();
  if (n == seen_) return;
  seen_ = n;
  if (loaded() && player_.lastKey() >= 0 && player_.lastKey() != down_) choose(player_.lastKey());
}

bool VoicePane::keyPressed(const juce::KeyPress& k) {
  if (stop_ == 0) return false;
  const int code = k.getKeyCode();
  if (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey) {
    const int graph = k.getModifiers().isShiftDown() ? 1 : 0;
    const Quantity& q = shownIn(graph);
    set(key_, juce::jlimit(q.lowest, q.highest, q.of(trimAt(key_)) + q.step * (code == juce::KeyPress::upKey ? 1 : -1)), graph);
    return true;
  }
  if (code == juce::KeyPress::leftKey || code == juce::KeyPress::rightKey) {
    choose(key_ + (code == juce::KeyPress::leftKey ? -1 : 1));
    if (hold_.getToggleState()) press(key_);
    return true;
  }
  return false;
}

void VoicePane::resized() {
  auto r = getLocalBounds().reduced(10, 6);
  r.removeFromTop(30);
  auto top = r.removeFromTop(28);
  listen_.setBounds(top.removeFromLeft(130));
  top.removeFromLeft(8);
  recorded_.setBounds(top.removeFromLeft(112));
  hold_.setBounds(top.removeFromLeft(116));
  sounds_.setBounds(top.removeFromLeft(164));
  reset_.setBounds(top.removeFromRight(std::min(120, top.getWidth())));
  r.removeFromTop(6);
  auto ranks = r.removeFromTop(26);
  names_.setBounds(ranks.removeFromRight(112));
  whole_.setBounds(ranks.removeFromRight(118));
  ranks.removeFromRight(8);
  parts_.setBounds(ranks);
  r.removeFromTop(6);
  about_.setBounds(r.removeFromTop(24));
  auto line = r.removeFromTop(26);
  auto left = line.removeFromLeft(line.getWidth() / 2 - 6);
  which_[0].setBounds(left.removeFromLeft(148));
  level_.setBounds(left);
  line.removeFromLeft(12);
  which_[1].setBounds(line.removeFromLeft(148));
  tuning_.setBounds(line);
  r.removeFromTop(8);
  view_.setBounds(r);
  layStrip();
}

void VoicePane::paint(juce::Graphics& g) {
  g.fillAll(kPane);
  const Stop* s = stop();
  g.setColour(kText);
  g.setFont(font(17.0f, true));
  g.drawText(s != nullptr ? str(s->name) + (loaded() ? juce::String() : juce::String("  (not loaded)")) : juce::String("Select a stop to hear and voice it"),
             getLocalBounds().reduced(10, 6).removeFromTop(28), juce::Justification::centredLeft, true);
}

}  // namespace composite
