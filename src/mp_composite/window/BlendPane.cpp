#include "BlendPane.h"

namespace composite {

using namespace look;

namespace {

std::unique_ptr<juce::Component> pressed(const juce::String& text, std::function<void()> clicked, const juce::String& tip) {
  auto b = std::make_unique<juce::TextButton>(text);
  b->setTooltip(tip);
  b->onClick = std::move(clicked);
  return b;
}

int countOf(const Sound& s) {
  int n = 0;
  for (const ElementInfo& i : elements()) n += s.get(i.id) != 0.0 ? 1 : 0;
  return n;
}

juce::String signedText(double v, int places) { return (v > 0 ? "+" : "") + juce::String(v, places); }

}  // namespace

SoundPanel::SoundPanel(Workshop& w, const juce::String& title, Get get, const juce::String& key) : shop_(w), title_(title), key_(key), get_(std::move(get)) {
  addAndMakeVisible(form_);
  fill();
  setSize(440, 560);
}

void SoundPanel::fill() {
  form_.clear();
  form_.heading(title_);
  form_.note("Each value is added to the recorded one, and to those of the levels above it.", 1);
  const Sound* now = get_(shop_.composite());
  if (now == nullptr) return;
  const Sound s = *now;
  const auto change = [this](std::function<void(Sound&)> what, const juce::String& merge) {
    shop_.edit(
        [&](Composite& c) {
          Sound* its = const_cast<Sound*>(get_(c));
          if (its == nullptr) return false;
          const Sound before = *its;
          what(*its);
          return !(*its == before);
        },
        merge);
  };
  juce::String group;
  for (const ElementInfo& i : elements()) {
    if (group != i.group) {
      group = i.group;
      form_.heading(group);
      if (i.wind && !shop_.composite().windAsRecorded) form_.note("Heard with \"Wind as recorded in each source\" on, in the In common tab.", 1);
    }
    form_.fader(i.name, s.get(i.id), i.lowest, i.highest, i.step, juce::String(" ") + i.unit,
                [change, id = i.id, key = key_ + i.key](double v) { change([&](Sound& x) { x.set(id, v); }, key); });
    if (!i.played) form_.note("Written in the organ; Masterpiece does not play this one yet.", 1);
  }
  form_.wide(pressed("All as recorded", [this, change] {
    change([](Sound& x) { x.clear(); }, {});
    // The button that called goes with the form.
    juce::MessageManager::callAsync([self = juce::Component::SafePointer<SoundPanel>(this)] {
      if (self != nullptr) self->fill();
    });
  }, "Every element here back to 0"));
  form_.resized();
}

void SoundPanel::open(juce::Component& beside, Workshop& w, const juce::String& title, Get get, const juce::String& key) {
  juce::CallOutBox::launchAsynchronously(std::make_unique<SoundPanel>(w, title, std::move(get), key), beside.getScreenBounds(), nullptr);
}

SoundButton::SoundButton(Workshop& w, const juce::String& name, SoundPanel::Get get, const juce::String& key, std::pair<int, int> of)
    : title(name), rank(of), shop_(w), get_(std::move(get)) {
  const int n = countOf(sound());
  setButtonText("Harmonics, release, wind..." + (n > 0 ? " (" + juce::String(n) + " set)" : juce::String()));
  setTooltip("Tone, release, tremulant, wind and touch of " + title + ". Drag it onto another of these buttons, or onto a stop in the Stops tab, to copy them there");
  onClick = [this, key] { SoundPanel::open(*this, shop_, title, get_, key); };
}

Sound SoundButton::sound() const {
  const Sound* now = get_(shop_.composite());
  return now != nullptr ? *now : Sound{};
}

void SoundButton::mouseDrag(const juce::MouseEvent& e) {
  TextButton::mouseDrag(e);
  if (e.getDistanceFromDragStart() < 8) return;
  if (auto* c = juce::DragAndDropContainer::findParentDragContainerFor(this); c != nullptr && !c->isDragAndDropActive()) c->startDragging(kDrag, this);
}

void SoundButton::paintOverChildren(juce::Graphics& g) {
  if (!over_) return;
  g.setColour(kAccent);
  g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 5.0f, 2.0f);
}

bool SoundButton::isInterestedInDragSource(const SourceDetails& d) { return d.description.toString() == kDrag && d.sourceComponent.get() != this; }

namespace {

// "Everything" and each group of elements the sound sets, as menu items.
void copyItems(juce::PopupMenu& m, const Sound& from, std::function<void(const std::string&)> take) {
  m.addItem("Copy everything", [take] { take({}); });
  std::vector<std::string> groups;
  for (const ElementInfo& i : elements())
    if (std::find(groups.begin(), groups.end(), i.group) == groups.end()) groups.push_back(i.group);
  for (const std::string& g : groups) {
    int n = 0;
    for (const ElementInfo& i : elements()) n += g == i.group && from.get(i.id) != 0.0 ? 1 : 0;
    m.addItem("Copy " + str(g).toLowerCase() + (n == 0 ? " (as recorded)" : ""), [take, g] { take(g); });
  }
}

}  // namespace

void SoundButton::itemDropped(const SourceDetails& d) {
  setOver(false);
  const auto* other = dynamic_cast<const SoundButton*>(d.sourceComponent.get());
  if (other == nullptr) return;
  const Sound from = other->sound();
  juce::PopupMenu m;
  m.addSectionHeader(other->title + " to " + title);
  // This button goes with the first change: nothing of it is kept.
  copyItems(m, from, [&shop = shop_, get = get_, from](const std::string& group) {
    shop.edit([&](Composite& c) {
      Sound* its = const_cast<Sound*>(get(c));
      if (its == nullptr) return false;
      const Sound before = *its;
      its->take(from, group);
      return !(*its == before);
    });
  });
  if (rank.first != 0 && other->rank.first != 0)
    m.addItem("Copy the settings of its single pipes", [&shop = shop_, a = other->rank, b = rank] {
      shop.edit([&](Composite& c) {
        const Stop* x = c.stop(a.first);
        Stop* y = c.stop(b.first);
        if (x == nullptr || y == nullptr || a.second >= static_cast<int>(x->ranks.size()) || b.second >= static_cast<int>(y->ranks.size())) return false;
        const auto pipes = x->ranks[static_cast<size_t>(a.second)].pipes;
        y->ranks[static_cast<size_t>(b.second)].pipes = pipes;
        return true;
      });
    });
  m.showMenuAsync(juce::PopupMenu::Options().withMousePosition());
}

void dropSoundOnStops(Workshop& w, const SoundButton& other, std::vector<int> stops) {
  const Stop* first = stops.empty() ? nullptr : w.composite().stop(stops.front());
  if (first == nullptr) return;
  const Sound from = other.sound();
  juce::PopupMenu m;
  m.addSectionHeader(other.title + " to " + (stops.size() == 1 ? str(first->name) : juce::String(static_cast<int>(stops.size())) + " stops"));
  copyItems(m, from, [&w, from, stops](const std::string& group) {
    w.edit([&](Composite& c) {
      bool any = false;
      for (const int id : stops)
        if (Stop* s = c.stop(id)) {
          const Sound before = s->sound;
          s->sound.take(from, group);
          any = any || !(before == s->sound);
        }
      return any;
    });
  });
  if (other.rank.first != 0 && stops.size() == 1 && other.rank.first != stops.front()) {
    m.addSeparator();
    for (const bool copy : {false, true})
      m.addItem(copy ? "Copy the rank into this stop" : "Move the rank into this stop", [&w, from = other.rank, to = stops.front(), copy] {
        if (!w.edit([&](Composite& c) { return c.rankTo(from.first, from.second, to, copy); })) w.tell("A stop keeps at least one rank: copy it, or move the whole stop");
      });
  }
  m.showMenuAsync(juce::PopupMenu::Options().withMousePosition());
}

std::unique_ptr<juce::Component> soundButton(Workshop& w, const juce::String& title, SoundPanel::Get get, const juce::String& key, std::pair<int, int> rank) {
  return std::make_unique<SoundButton>(w, title, std::move(get), key, rank);
}

BlendPane::BlendPane(Workshop& w) : shop_(w) {
  addAndMakeVisible(form_);
  shop_.addChangeListener(this);
  rebuild();
}
BlendPane::~BlendPane() { shop_.removeChangeListener(this); }
void BlendPane::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); }

void BlendPane::rebuild() {
  const Composite& c = shop_.composite();
  juce::String now;
  now << static_cast<int>(shop_.figures().size()) << "." << shop_.figuresCount() << (shop_.busy().isNotEmpty() ? "b" : "") << like_ << "/" << countOf(c.sound);
  for (const SourceRef& s : c.sources) now << "|" << s.id << str(s.name) << juce::String(s.levelDb, 1) << str(s.sound.text());
  for (const SoundGroup& g : c.groups) now << "g" << g.id << str(g.name);
  if (now == shown_) return;
  shown_ = now;
  juce::MessageManager::callAsync([self = juce::Component::SafePointer<BlendPane>(this)] {
    if (self != nullptr && dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) == nullptr && !juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) self->fill();
    else if (self != nullptr) self->shown_.clear();
  });
}

void BlendPane::told(const juce::String& what, const Evened& e) {
  juce::String t = what + ": " + juce::String(e.changed) + (e.changed == 1 ? " rank" : " ranks") + " set";
  if (e.tooShort > 0) t << ", " << e.tooShort << " already end sooner";
  if (e.without > 0) t << ", " << e.without << " have no release of their own";
  if (e.unknown > 0) t << ", " << e.unknown << " could not be measured";
  shop_.tell(t);
}

void BlendPane::fill() {
  const Composite& c = shop_.composite();
  const Figures& known = shop_.figures();
  Form& f = form_;
  f.clear();
  f.heading("The organs side by side");
  f.note("Three notes of every rank are read and measured: the length of the release, the level, and how strong the upper harmonics are.", 2);
  f.wide(pressed(known.empty() ? "Measure the ranks" : "Measure again", [this] { shop_.measure(); }, "Samples in an archive come out to a folder first"));
  double shortest = 0.0;
  if (!known.empty())
    for (const SourceRef& s : c.sources) {
      const OrganFigures o = organFigures(c, known, s.id);
      juce::String t = str(s.name) + ":  ";
      if (o.ranks == 0) t << "nothing measured";
      else
        t << (o.seconds > 0.0 ? juce::String(o.seconds, 1) + " s release" : juce::String("release unknown")) << ",  " << juce::String(o.levelDb, 1) << " dB,  harmonics "
          << signedText(o.brightDb, 1) << " dB,  " << o.ranks << " ranks";
      f.note(t);
      if (o.seconds > 0.0 && (shortest == 0.0 || o.seconds < shortest)) shortest = o.seconds;
    }
  if (!known.empty()) {
    juce::StringArray organs;
    int chosen = 0;
    for (size_t i = 0; i < c.sources.size(); ++i) {
      organs.add(str(c.sources[i].name));
      if (c.sources[i].id == like_) chosen = static_cast<int>(i);
    }
    if (!c.sources.empty()) like_ = c.sources[static_cast<size_t>(chosen)].id;
    f.note("Each one is set on its own, or left to the ear: what a button writes shows in the faders, and can be moved there.", 2);
    const auto pair = [&](const juce::String& text, const juce::String& tip, std::function<Evened(Composite&)> make, std::function<bool(Composite&)> back) {
      std::vector<std::unique_ptr<juce::Component>> two;
      two.push_back(pressed(text, [this, text, make = std::move(make)] {
        Evened e;
        shop_.edit([&](Composite& x) { return (e = make(x)).changed > 0; });
        told(text, e);
      }, tip));
      two.push_back(pressed("As recorded", [this, back = std::move(back)] { shop_.edit(back); }, "This characteristic alone, back to what was recorded"));
      f.line(std::move(two));
    };
    f.heading("Release length");
    f.choice("Shorten to", juce::StringArray{"The shortest organ" + (shortest > 0.0 ? " (" + juce::String(shortest, 1) + " s)" : juce::String()), juce::String("A length of my own")}, shortest_ ? 0 : 1, [this](int i) {
      shortest_ = i == 0;
      shown_.clear();
      rebuild();
    });
    if (!shortest_) f.fader("Length", seconds_, 0.2, 12.0, 0.1, " s", [this](double v) { seconds_ = v; });
    pair("Shorten the longer releases", "They die away faster, with no cut. A release already shorter stays as it is",
         [this](Composite& x) { return evenReleases(x, shop_.figures(), shortest_ ? shortestRelease(x, shop_.figures()) : seconds_); }, plainReleases);
    f.heading("Level and brightness");
    f.choice("Follow", organs, chosen, [this](int i) {
      const auto& all = shop_.composite().sources;
      if (i >= 0 && i < static_cast<int>(all.size())) like_ = all[static_cast<size_t>(i)].id;
    });
    pair("Same level", "Each organ to the level of the one above, by stops of the same family and footage. The balance inside an organ stays",
         [this](Composite& x) { return x.source(like_) != nullptr ? evenLevels(x, shop_.figures(), like_) : Evened{}; }, plainLevels);
    pair("Same brightness", "The upper harmonics of each organ to those of the one above, by 6 dB at most",
         [this](Composite& x) { return x.source(like_) != nullptr ? evenBrightness(x, shop_.figures(), like_) : Evened{}; }, plainBrightness);
  }

  f.heading("Sound of the whole");
  f.wide(soundButton(shop_, "the whole composite", [](const Composite& x) { return &x.sound; }, "sound.c."));
  for (const SourceRef& s : c.sources)
    f.row(str(s.name), soundButton(shop_, str(s.name), [id = s.id](const Composite& x) -> const Sound* {
      const SourceRef* r = x.source(id);
      return r != nullptr ? &r->sound : nullptr;
    }, "sound.o" + juce::String(s.id) + "."));

  f.heading("A new perspective");
  f.note("The same ranks once more, under a slider and on an output of their own: a room behind a dry set, or a close sound beside a distant one. It doubles the voices of what it copies.", 3);
  f.text("Name", name_, [this](const juce::String& t) {
    if (t.trim().isNotEmpty()) name_ = t.trim();
  });
  juce::StringArray from{"Every rank that plays"};
  int at = 0;
  for (size_t i = 0; i < c.groups.size(); ++i) {
    from.add(str(c.groups[i].name));
    if (c.groups[i].id == from_) at = static_cast<int>(i) + 1;
  }
  if (at == 0) from_ = 0;
  f.choice("Made from", from, at, [this](int i) {
    const auto& all = shop_.composite().groups;
    from_ = i > 0 && i <= static_cast<int>(all.size()) ? all[static_cast<size_t>(i - 1)].id : 0;
  });
  f.fader("Level", roomDb_, -24.0, 12.0, 0.1, " dB", [this](double v) { roomDb_ = v; });
  f.fader("Treble", roomTreble_, -12.0, 12.0, 0.1, " dB", [this](double v) { roomTreble_ = v; });
  f.wide(pressed("Make it", [this] {
    int made = 0;
    shop_.edit([&](Composite& x) {
      Sound s;
      s.set(Element::Treble, roomTreble_);
      made = x.makePerspective(shop_.shelf(), name_.toStdString(), from_, roomDb_, s);
      return made != 0;
    });
    shop_.tell(made != 0 ? name_ + " is ready: its level, output and sound are in the Sound tab" : juce::String("No rank plays there"));
  }, "The Sound tab sets its output, and sends any position to it; a stop's properties send a single rank"));
  f.resized();
}

}  // namespace composite
