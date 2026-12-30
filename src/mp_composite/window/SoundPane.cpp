// The Sound tab: the microphone positions the organs were recorded from, which
// of them play, how loud, and which go together to one slider and output.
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

}  // namespace

SoundPane::SoundPane(Workshop& w) : shop_(w) {
  addAndMakeVisible(form_);
  shop_.addChangeListener(this);
  rebuild();
}
SoundPane::~SoundPane() { shop_.removeChangeListener(this); }
void SoundPane::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); }

void SoundPane::rebuild() {
  const Composite& c = shop_.composite();
  juce::String now;
  now << shop_.benchGigabytes() << shop_.benchFolder().getFullPathName();
  for (const SoundGroup& g : c.groups) now << "g" << g.id << str(g.name) << g.output;
  for (const SourceRef& s : c.sources) {
    now << "|" << s.id << str(s.name) << static_cast<int>(shop_.organ(s.id) != nullptr);
    for (const Position& p : s.positions) now << str(p.name) << static_cast<int>(p.on) << p.group;
  }
  if (now == shown_) return;
  shown_ = now;
  juce::MessageManager::callAsync([self = juce::Component::SafePointer<SoundPane>(this)] {
    if (self != nullptr) self->fill();
  });
}

void SoundPane::fill() {
  const Composite& c = shop_.composite();
  Form& f = form_;
  f.clear();
  f.heading("Perspectives");
  f.note("What plays in one perspective shares a slider on the console, an output and a sound. A position outside them has a slider of its own. The Blend tab makes a perspective out of another.", 3);
  std::vector<std::unique_ptr<juce::Component>> two;
  two.push_back(pressed("Same positions together", [this] {
    shop_.edit([this](Composite& x) { return x.groupByPosition(shop_.shelf()); });
  }, "One perspective for each name: every organ's front in Front, every rear in Rear"));
  two.push_back(pressed("New perspective", [this] {
    shop_.edit([](Composite& x) { return x.addGroup({}) != 0; });
  }, "An empty one; positions are sent to it below, and single ranks from a stop's properties"));
  f.line(std::move(two));
  juce::StringArray outputs{"As the player has it"}, sliders{"A slider of its own"};
  for (int i = 1; i <= 16; ++i) outputs.add("Output " + juce::String(i));
  for (const SoundGroup& g : c.groups) {
    sliders.add(str(g.name));
    const auto set = [this, id = g.id](std::function<void(SoundGroup&)> change, const juce::String& merge = {}) {
      shop_.edit(
          [&](Composite& x) {
            SoundGroup* its = x.group(id);
            if (its == nullptr) return false;
            change(*its);
            return true;
          },
          merge);
    };
    f.text("Name", str(g.name), [set](const juce::String& t) {
      if (t.trim().isNotEmpty()) set([&](SoundGroup& x) { x.name = t.trim().toStdString(); });
    });
    f.fader("Level", g.levelDb, -24.0, 12.0, 0.1, " dB", [set, id = g.id](double v) { set([&](SoundGroup& x) { x.levelDb = v; }, "gl" + juce::String(id)); });
    f.choice("Plays on", outputs, std::min(g.output, 16), [set](int i) { set([&](SoundGroup& x) { x.output = i; }); });
    f.wide(soundButton(shop_, str(g.name), [id = g.id](const Composite& x) -> const Sound* {
      const SoundGroup* its = x.group(id);
      return its != nullptr ? &its->sound : nullptr;
    }, "sound.g" + juce::String(g.id) + "."));
    f.wide(pressed("Remove " + str(g.name), [this, id = g.id] { shop_.edit([&](Composite& x) { return x.removeGroup(id); }); }, "Its positions get sliders of their own again; ranks copied for it go"));
  }

  for (const SourceRef& s : c.sources) {
    f.heading(str(s.name));
    const SourceOrgan* o = shop_.organ(s.id);
    if (o == nullptr) {
      f.note("Not found.");
      continue;
    }
    const Positions known(*o);
    if (known.all().empty()) {
      f.note("Recorded from one position, or its ranks name none.");
      continue;
    }
    std::map<std::string, int> ranks;
    for (const SourceRank& k : o->ranks)
      if (!k.noise && k.pipes > 0) ++ranks[known.of(k)];
    for (const auto& [name, count] : ranks) {
      const Position p = s.position(name);
      const auto set = [this, id = s.id, name = name](std::function<void(Position&)> change, const juce::String& merge = {}) {
        shop_.edit(
            [&](Composite& x) {
              SourceRef* r = x.source(id);
              if (r == nullptr) return false;
              change(r->setPosition(name));
              return true;
            },
            merge);
      };
      f.tick((name.empty() ? juce::String("no position named") : str(name)) + ", " + juce::String(count) + (count == 1 ? " rank" : " ranks"), p.on,
             [set](bool on) { set([&](Position& x) { x.on = on; }); }, "Off, its ranks are neither loaded nor played");
      f.wide(pressed("Import the whole perspective", [this, id = s.id, name = name] {
        int made = 0, added = 0;
        shop_.edit([&](Composite& x) { return (made = x.importPosition(shop_.shelf(), id, name, added)) != 0; });
        const SoundGroup* g = shop_.composite().group(made);
        shop_.tell(g != nullptr ? str(g->name) + ": " + juce::String(added) + (added == 1 ? " stop added" : " stops added") : juce::String("No stop plays from there"));
      }, "Every stop of the organ, with the ranks recorded from here, under one slider. Stops already in the composite get these ranks beside their own"));
      if (!p.on) continue;
      f.fader("Level", p.levelDb, -24.0, 12.0, 0.1, " dB",
              [set, key = "pl" + juce::String(s.id) + str(name)](double v) { set([&](Position& x) { x.levelDb = v; }, key); });
      int in = 0;
      for (size_t i = 0; i < c.groups.size(); ++i)
        if (c.groups[i].id == p.group) in = static_cast<int>(i) + 1;
      f.choice("Goes to", sliders, in, [this, set](int i) {
        const auto& groups = shop_.composite().groups;
        const int to = i > 0 && i <= static_cast<int>(groups.size()) ? groups[static_cast<size_t>(i - 1)].id : 0;
        set([&](Position& x) { x.group = to; });
      });
    }
  }

  f.heading("Samples out of archives");
  f.note("A stop listened to from an archive leaves its samples in a folder, so the next one of that organ is there at once. The organs not used for longest make room.", 3);
  f.text("Up to, in GB", juce::String(shop_.benchGigabytes()), [this](const juce::String& t) {
    if (t.getIntValue() > 0) shop_.setBenchGigabytes(t.getIntValue());
  });
  f.note("In " + shop_.benchFolder().getFullPathName(), 2);
  f.wide(pressed("Another folder...", [this] {
    chooser_ = std::make_unique<juce::FileChooser>("A folder for the samples taken out of archives", shop_.benchFolder());
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this](const juce::FileChooser& c) { shop_.setBenchFolder(c.getResult()); });
  }, "On a fast disk with room; the samples in the old folder are cleared"));
  f.wide(pressed("Clear them", [this] { shop_.clearBench(); }, "Only what Masterpiece took out of archives"));
  f.resized();
}

}  // namespace composite
