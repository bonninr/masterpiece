#include "BlendPane.h"

#include <cmath>
#include <set>

namespace composite {

using namespace look;

namespace {

juce::String footageText(const std::string& f) { return f.empty() ? juce::String() : feet(f) > 0 ? str(f) + "'" : str(f); }

juce::String decibels(double v) { return (v > 0 ? "+" : "") + juce::String(v, 1) + " dB"; }

// A division's palette: enamel colours that read well behind white letters.
const char* const kPalette[] = {"#3f7d4e", "#b48a1e", "#2f5f9e", "#6d4a94", "#a3342f", "#5d6470", "#1f7f86", "#a45a1f", "#7a2f55", "#4d5a24", "#2d3a4f", "#8c7b5a"};

class Swatches : public juce::Component {
 public:
  Swatches(std::string now, std::function<void(const std::string&)> set) : now_(std::move(now)), set_(std::move(set)) {}
  void paint(juce::Graphics& g) override {
    for (int i = 0; i < 12; ++i) {
      const juce::Rectangle<float> r = cell(i).toFloat().reduced(1.5f);
      g.setColour(colourOf(kPalette[i]));
      g.fillRoundedRectangle(r, 3.0f);
      if (now_ == kPalette[i]) {
        g.setColour(kText);
        g.drawRoundedRectangle(r, 3.0f, 2.0f);
      }
    }
  }
  void mouseUp(const juce::MouseEvent& e) override {
    for (int i = 0; i < 12; ++i)
      if (cell(i).contains(e.getPosition())) {
        now_ = kPalette[i];
        set_(now_);
        repaint();
      }
  }

 private:
  juce::Rectangle<int> cell(int i) const {
    const int w = getWidth() / 6, h = getHeight() / 2;
    return {i % 6 * w, i / 6 * h, w, h};
  }
  std::string now_;
  std::function<void(const std::string&)> set_;
};

std::unique_ptr<juce::Component> button(const juce::String& text, std::function<void()> clicked, const juce::String& tip = {}) {
  auto b = std::make_unique<juce::TextButton>(text);
  b->setTooltip(tip);
  b->onClick = std::move(clicked);
  return b;
}

}  // namespace

// --- sources -------------------------------------------------------------

class SourcesPane::Node : public juce::TreeViewItem {
 public:
  Node(SourcesPane& p, Pick k, juce::String t, juce::String n) : pane(p), pick(k), text(std::move(t)), note(std::move(n)) {}
  bool mightContainSubItems() override { return getNumSubItems() > 0; }
  juce::String getUniqueName() const override {
    return juce::String(static_cast<int>(pick.what)) + ":" + juce::String(pick.source) + ":" + juce::String(pick.id) + (pick.what == Pick::What::Rank ? ":" + text : juce::String());
  }
  int getItemHeight() const override { return pick.what == Pick::What::Organ ? 26 : 21; }
  void paintItem(juce::Graphics& g, int w, int h) override {
    if (isSelected()) {
      g.setColour(kChosen);
      g.fillRect(0, 0, w, h);
    }
    const bool organ = pick.what == Pick::What::Organ;
    g.setFont(font(organ ? 15.0f : 14.0f, organ || pick.what == Pick::What::Division));
    const int right = juce::roundToInt(juce::GlyphArrangement::getStringWidth(font(12.0f), note)) + 8;
    g.setColour(pick.what == Pick::What::Rank ? kDim : kText);
    g.drawText(text, 3, 0, w - right - 6, h, juce::Justification::centredLeft, true);
    g.setColour(kDim);
    g.setFont(font(12.0f));
    g.drawText(note, w - right, 0, right - 4, h, juce::Justification::centredRight, false);
  }
  void itemSelectionChanged(bool now) override {
    if (now && pick.what == Pick::What::Organ) pane.shop_.select({Selection::Kind::Source, pick.source, {}});
    pane.add_.setEnabled(!pane.picked().empty());
    pane.hear_.setEnabled(pane.picked().size() == 1 && pick.what != Pick::What::Organ && pick.what != Pick::What::Division);
  }
  void itemDoubleClicked(const juce::MouseEvent&) override {
    if (pick.id != 0 || pick.what == Pick::What::Organ) pane.shop_.add({pick});
  }
  juce::var getDragSourceDescription() override { return juce::String(kDrag); }

  SourcesPane& pane;
  Pick pick;
  juce::String text, note;
};

SourcesPane::SourcesPane(Workshop& w) : shop_(w) {
  search_.setTextToShowWhenEmpty("Search stops, ranks, divisions", kDim);
  search_.onTextChange = [this] { filtered(); };
  keys_.addItemList({"Every keyboard", "Pedal", "Manuals"}, 1);
  family_.addItemList({"Every family", "Principals", "Flutes", "Strings", "Reeds", "Mixtures", "Others"}, 1);
  for (juce::ComboBox* b : {&organ_, &keys_, &family_, &footage_, &position_}) {
    b->setSelectedItemIndex(0, juce::dontSendNotification);
    b->onChange = [this] { filtered(); };
    addAndMakeVisible(b);
  }
  position_.setTooltip("Stops recorded from this microphone position. Added while it is chosen, they play this position alone; the others stay in the stop, off");
  more_.setTooltip("Recorded tremulants, swell boxes, stops not played yet");
  more_.onClick = [this] {
    juce::PopupMenu m;
    const auto item = [&](const juce::String& text, bool& on) {
      m.addItem(text, true, on, [this, &on] {
        on = !on;
        filtered();
      });
    };
    item("With the tremulant recorded", recordedTremulant_);
    item("In a swell box", enclosed_);
    item("Not in the composite yet", unused_);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(more_));
  };
  noFilter_.setTooltip("Shows everything again");
  noFilter_.onClick = [this] {
    for (juce::ComboBox* b : {&organ_, &keys_, &family_, &footage_, &position_}) b->setSelectedItemIndex(0, juce::dontSendNotification);
    recordedTremulant_ = enclosed_ = unused_ = false;
    search_.setText({}, false);
    filtered();
  };
  addShown_.setTooltip("Adds every stop the filters leave, pedal to the pedal and manuals to the division last clicked");
  addShown_.onClick = [this] { shop_.add(shown()); };
  tree_.setMultiSelectEnabled(true);
  tree_.setRootItemVisible(false);
  tree_.setDefaultOpenness(false);
  tree_.setColour(juce::TreeView::backgroundColourId, kPane);
  tree_.setIndentSize(16);
  empty_.setText("Open the organs the composite takes its stops from.\n\nA definition, a GrandOrgue file or a set still in its archives: only the definition is read.",
                 juce::dontSendNotification);
  empty_.setJustificationType(juce::Justification::centred);
  empty_.setColour(juce::Label::textColourId, kDim);
  addOrgan_.onClick = [this] {
    if (onAddOrgan) onAddOrgan();
  };
  add_.setTooltip("Adds what is selected: a pedal's stops to the pedal, a manual's to the division last clicked. A double click does the same");
  add_.onClick = [this] { shop_.add(picked()); };
  hear_.setTooltip("Loads this one stop in the player and plays a few notes");
  hear_.onClick = [this] {
    if (const auto p = picked(); p.size() == 1 && onAudition) onAudition(p.front());
  };
  add_.setEnabled(false);
  hear_.setEnabled(false);
  for (juce::Component* c : std::initializer_list<juce::Component*>{&search_, &tree_, &addOrgan_, &add_, &hear_, &more_, &noFilter_, &addShown_, &empty_}) addAndMakeVisible(c);
  shop_.addChangeListener(this);
  rebuild();
}

SourcesPane::~SourcesPane() {
  shop_.removeChangeListener(this);
  tree_.setRootItem(nullptr);
}

void SourcesPane::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); }

// What the filters offer follows the open organs.
void SourcesPane::fillChoices() {
  juce::String now;
  for (const SourceRef& r : shop_.composite().sources) now << "|" << r.id << (shop_.organ(r.id) != nullptr ? "+" : "-") << str(r.name);
  if (now == choices_) return;
  choices_ = now;
  const auto fill = [](juce::ComboBox& box, const juce::String& all, const juce::StringArray& items) {
    const juce::String was = box.getText();
    box.clear(juce::dontSendNotification);
    box.addItem(all, 1);
    box.addItemList(items, 2);
    box.setSelectedItemIndex(std::max(0, items.indexOf(was) + 1), juce::dontSendNotification);
  };
  juce::StringArray organs, footages, positions;
  organIds_.clear();
  for (const SourceRef& r : shop_.composite().sources) {
    organs.add(str(r.name));
    organIds_.push_back(r.id);
  }
  for (const std::string& f : footagesIn(shop_.shelf())) footages.add(footageText(f));
  footages.add("Mixtures");
  for (const std::string& p : positionsIn(shop_.shelf())) positions.add(str(p));
  fill(organ_, "Every organ", organs);
  fill(footage_, "Every footage", footages);
  fill(position_, "Every position", positions);
  position_.setEnabled(!positions.isEmpty());
}

Filter SourcesPane::filter() const {
  Filter f;
  f.words = search_.getText().trim().toStdString();
  if (const int i = organ_.getSelectedItemIndex() - 1; i >= 0 && i < static_cast<int>(organIds_.size())) f.sources = {organIds_[static_cast<size_t>(i)]};
  f.keys = keys_.getSelectedItemIndex() == 1 ? Filter::Keys::Pedal : keys_.getSelectedItemIndex() == 2 ? Filter::Keys::Manuals : Filter::Keys::Any;
  static const char* const kFamilies[] = {"principal", "flute", "string", "reed", "mixture", "other"};
  if (const int i = family_.getSelectedItemIndex() - 1; i >= 0 && i < 6) f.family = kFamilies[i];
  if (footage_.getSelectedItemIndex() > 0) f.footage = footage_.getText() == "Mixtures" ? "mixture" : footage_.getText().trimCharactersAtEnd("'").toStdString();
  if (position_.getSelectedItemIndex() > 0) f.position = position_.getText().toStdString();
  f.recordedTremulant = recordedTremulant_;
  f.enclosed = enclosed_;
  f.unused = unused_;
  return f;
}

void SourcesPane::filtered() {
  shop_.addFrom(position_.getSelectedItemIndex() > 0 ? position_.getText().toStdString() : std::string());
  shown_.clear();
  rebuild();
}

std::vector<Pick> SourcesPane::shown() const {
  std::vector<Pick> all;
  for (const Found& f : found_) {
    if (f.stop != 0) all.push_back({Pick::What::Stop, f.source, f.stop});
    else
      for (const long long id : f.ranks) all.push_back({Pick::What::Rank, f.source, id});
  }
  return all;
}

void SourcesPane::rebuild() {
  fillChoices();
  const Filter f = filter();
  juce::String now = choices_;
  now << str(f.words) << "/" << organ_.getSelectedItemIndex() << "/" << keys_.getSelectedItemIndex() << "/" << str(f.family) << "/" << str(f.footage) << "/"
      << str(f.position) << "/" << static_cast<int>(f.recordedTremulant) << static_cast<int>(f.enclosed) << static_cast<int>(f.unused);
  // What is not played yet changes with every stop added.
  if (f.unused)
    for (const Stop& s : shop_.composite().stops) now << "," << s.id;
  empty_.setVisible(shop_.composite().sources.empty());
  if (now == shown_ && root_ != nullptr) return;
  shown_ = now;
  const bool narrow = !f.empty();
  found_ = matching(shop_.composite(), shop_.shelf(), f);
  noFilter_.setEnabled(narrow);
  more_.setButtonText(recordedTremulant_ || enclosed_ || unused_ ? "More *" : "More");
  int count = 0;
  for (const Found& x : found_) count += x.stop != 0 ? 1 : static_cast<int>(x.ranks.size());
  addShown_.setButtonText("Add all " + juce::String(count));
  addShown_.setEnabled(narrow && count > 0);

  const std::unique_ptr<juce::XmlElement> open = root_ != nullptr ? tree_.getOpennessState(true) : nullptr;
  tree_.setRootItem(nullptr);
  root_ = std::make_unique<Node>(*this, Pick{}, "", "");
  std::map<int, std::vector<const Found*>> of;
  for (const Found& x : found_) of[x.source].push_back(&x);
  for (const SourceRef& r : shop_.composite().sources) {
    const SourceOrgan* o = shop_.organ(r.id);
    const auto its = of.find(r.id);
    if (narrow && o != nullptr && its == of.end()) continue;
    const int stops = its == of.end() ? 0 : static_cast<int>(std::count_if(its->second.begin(), its->second.end(), [](const Found* x) { return x->stop != 0; }));
    auto* organ = new Node(*this, {Pick::What::Organ, r.id, 0}, str(r.name), o != nullptr ? juce::String(stops) + (stops == 1 ? " stop" : " stops") : "not found");
    root_->addSubItem(organ);
    if (o == nullptr || its == of.end()) continue;
    const Positions positions(*o);
    const auto rankNode = [&](const SourceRank& k) {
      return new Node(*this, {Pick::What::Rank, r.id, k.id}, str(k.name), footageText(k.footage()) + "  " + juce::String(k.pipes) + (k.sampledTremulant ? "  trem." : ""));
    };
    std::map<long long, Node*> divisions;
    for (const Found* x : its->second) {
      auto [at, made] = divisions.try_emplace(x->division, nullptr);
      if (made) {
        juce::String name = "Ranks without a stop";
        for (const SourceDivision& d : o->divisions)
          if (d.id == x->division && x->stop != 0) name = str(d.name);
        at->second = new Node(*this, {Pick::What::Division, r.id, x->division}, name, "");
        organ->addSubItem(at->second);
      }
      Node* under = at->second;
      if (x->stop != 0) {
        const SourceStop* s = o->stop(x->stop);
        if (s == nullptr) continue;
        under = new Node(*this, {Pick::What::Stop, r.id, s->id}, str(s->name), x->ranks.size() > 1 ? juce::String(static_cast<int>(x->ranks.size())) + " ranks" : juce::String());
        at->second->addSubItem(under);
      }
      for (const long long id : x->ranks)
        if (const SourceRank* k = o->rank(id); k != nullptr && (f.position.empty() || positions.of(*k) == f.position)) under->addSubItem(rankNode(*k));
    }
    for (auto& [id, node] : divisions) {
      node->note = juce::String(node->getNumSubItems());
      if (narrow && count <= 400) node->setOpen(true);
    }
    if (narrow || shop_.composite().sources.size() == 1) organ->setOpen(true);
  }
  tree_.setRootItem(root_.get());
  root_->setOpen(true);
  if (open != nullptr && !narrow) tree_.restoreOpennessState(*open, false);
}

std::vector<Pick> SourcesPane::picked() const {
  std::vector<Pick> all;
  for (int i = 0; i < tree_.getNumSelectedItems(); ++i)
    if (const auto* n = dynamic_cast<const Node*>(tree_.getSelectedItem(i)))
      if (n->pick.what == Pick::What::Organ || n->pick.id != 0) all.push_back(n->pick);
  return all;
}

void SourcesPane::resized() {
  auto r = getLocalBounds();
  r.removeFromTop(28);
  auto top = r.removeFromTop(32).reduced(6, 3);
  addOrgan_.setBounds(top.removeFromRight(104));
  top.removeFromRight(6);
  search_.setBounds(top);
  const auto row = [&r](std::initializer_list<juce::Component*> across) {
    auto line = r.removeFromTop(28).reduced(6, 2);
    const int n = static_cast<int>(across.size()), w = (line.getWidth() - 4 * (n - 1)) / n;
    for (juce::Component* c : across) {
      c->setBounds(line.removeFromLeft(w));
      line.removeFromLeft(4);
    }
  };
  row({&organ_, &keys_});
  row({&family_, &footage_});
  row({&position_, &more_, &noFilter_});
  auto low = r.removeFromBottom(34).reduced(6, 4);
  hear_.setBounds(low.removeFromRight(58));
  low.removeFromRight(6);
  addShown_.setBounds(low.removeFromRight(84));
  low.removeFromRight(6);
  add_.setBounds(low);
  tree_.setBounds(r);
  empty_.setBounds(r.reduced(20));
}

void SourcesPane::paint(juce::Graphics& g) {
  g.fillAll(kPane);
  title(g, getLocalBounds().removeFromTop(28), "Sources");
}

// --- stops ---------------------------------------------------------------

class StopsPane::Column : public juce::Component, public juce::ListBoxModel, public juce::DragAndDropTarget {
 public:
  Column(StopsPane& p, int id) : pane(p), division(id) {
    list.setModel(this);
    list.setMultipleSelectionEnabled(true);
    list.setRowHeight(22);
    list.setColour(juce::ListBox::backgroundColourId, kPane);
    addAndMakeVisible(list);
  }
  void refresh() {
    stops.clear();
    for (const Stop* s : pane.shop_.composite().stopsOf(division)) stops.push_back(s->id);
    list.updateContent();
    juce::SparseSet<int> rows;
    const Selection& chosen = pane.shop_.selection();
    if (chosen.kind == Selection::Kind::Stops)
      for (size_t i = 0; i < stops.size(); ++i)
        if (chosen.has(stops[i])) rows.addRange({static_cast<int>(i), static_cast<int>(i) + 1});
    if (rows != list.getSelectedRows()) list.setSelectedRows(rows, juce::dontSendNotification);
    list.repaint();
    repaint();
  }
  const Division* its() const { return pane.shop_.composite().division(division); }
  void resized() override { list.setBounds(getLocalBounds().withTrimmedTop(40).reduced(1, 1)); }
  void paint(juce::Graphics& g) override {
    const Division* d = its();
    if (d == nullptr) return;
    g.fillAll(kPane);
    auto head = getLocalBounds().removeFromTop(40);
    g.setColour(colourOf(d->colour).darker(0.25f));
    g.fillRect(head);
    if (pane.shop_.target() == division) {
      g.setColour(kAccent);
      g.fillRect(head.removeFromBottom(3));
    }
    g.setColour(juce::Colours::white);
    g.setFont(font(16.0f, true));
    g.drawText(str(d->name), 8, 3, getWidth() - 16, 19, juce::Justification::centredLeft, true);
    g.setFont(font(12.0f));
    juce::String about = juce::String(static_cast<int>(stops.size())) + (stops.size() == 1 ? " stop" : " stops");
    if (d->enclosed || d->encloseAll) about << ", enclosed";
    if (d->tremulant) about << ", tremulant";
    g.setColour(juce::Colours::white.withAlpha(0.75f));
    g.drawText(about, 8, 20, getWidth() - 16, 16, juce::Justification::centredLeft, true);
  }
  void paintOverChildren(juce::Graphics& g) override {
    if (stops.empty()) {
      g.setColour(kDim);
      g.setFont(font(13.0f));
      g.drawFittedText("Drop stops here", getLocalBounds().withTrimmedTop(50).removeFromTop(40), juce::Justification::centred, 2);
    }
    g.setColour(over ? kAccent : kLine);
    g.drawRect(getLocalBounds(), over ? 2 : 1);
    if (over && line >= 0) g.fillRect(2, line - 1, getWidth() - 4, 3);
    if (over && onto >= 0 && onto < getNumRows()) g.drawRect(list.getRowPosition(onto, true).translated(list.getX(), list.getY()), 2);
  }
  void mouseDown(const juce::MouseEvent&) override { pane.shop_.select({Selection::Kind::Division, division, {}}); }

  int getNumRows() override { return static_cast<int>(stops.size()); }
  void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override {
    if (row < 0 || row >= getNumRows()) return;
    const Stop* s = pane.shop_.composite().stop(stops[static_cast<size_t>(row)]);
    if (s == nullptr) return;
    if (selected) g.fillAll(kChosen);
    else if (row % 2 == 1) g.fillAll(kRow.withAlpha(0.45f));
    const Division* d = its();
    g.setColour(d != nullptr ? colourOf(d->colour) : kDim);
    g.fillRoundedRectangle(4.0f, 5.0f, 4.0f, static_cast<float>(h) - 10.0f, 2.0f);
    g.setFont(font(14.0f));
    g.setColour(s->family == "reed" ? juce::Colour(0xffe99a8d) : kText);
    const juce::String f = footageText(s->footage);
    g.drawText(str(s->footage.empty() ? s->name : nameWithoutFootage(s->name)), 13, 0, w - 60, h, juce::Justification::centredLeft, true);
    g.setColour(kDim);
    g.setFont(font(13.0f));
    g.drawText(f, w - 50, 0, 44, h, juce::Justification::centredRight, false);
  }
  juce::String getTooltipForRow(int row) override {
    const Stop* s = row >= 0 && row < getNumRows() ? pane.shop_.composite().stop(stops[static_cast<size_t>(row)]) : nullptr;
    if (s == nullptr) return {};
    std::set<int> from;
    for (const RankUse& u : s->ranks) from.insert(u.source);
    juce::StringArray names;
    for (const int id : from)
      if (const SourceRef* r = pane.shop_.composite().source(id)) names.add(str(r->name));
    return str(s->name) + ", from " + names.joinIntoString(" and ");
  }
  void selectedRowsChanged(int) override {
    Selection s{Selection::Kind::Stops, 0, {}};
    const juce::SparseSet<int> rows = list.getSelectedRows();
    for (int i = 0; i < rows.size(); ++i)
      if (rows[i] < getNumRows()) s.stops.push_back(stops[static_cast<size_t>(rows[i])]);
    if (!s.stops.empty()) pane.shop_.select(std::move(s));
  }
  void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override {
    if (row >= 0 && row < getNumRows() && pane.onVoice) pane.onVoice(stops[static_cast<size_t>(row)]);
  }
  void deleteKeyPressed(int) override {
    const std::vector<int> gone = pane.shop_.selection().stops;
    pane.shop_.edit([&](Composite& c) {
      bool any = false;
      for (const int id : gone) any = c.removeStop(id) || any;
      return any;
    });
  }
  juce::var getDragSourceDescription(const juce::SparseSet<int>&) override { return juce::String(StopsPane::kDrag); }

  bool isInterestedInDragSource(const SourceDetails& d) override {
    return d.description.toString() == StopsPane::kDrag || d.description.toString() == SourcesPane::kDrag || d.description.toString() == SoundButton::kDrag;
  }
  void itemDragEnter(const SourceDetails& d) override { itemDragMove(d); }
  void itemDragMove(const SourceDetails& d) override {
    over = true;
    const auto p = list.getLocalPoint(this, d.localPosition);
    if (d.description.toString() == SoundButton::kDrag) {
      onto = list.getRowContainingPosition(juce::jlimit(1, list.getWidth() - 2, p.x), p.y);
      line = -1;
      repaint();
      return;
    }
    const int row = juce::jlimit(0, getNumRows(), list.getInsertionIndexForPosition(juce::jlimit(1, list.getWidth() - 2, p.x), juce::jmax(0, p.y)));
    at = row < 0 ? getNumRows() : row;
    const auto r = list.getRowPosition(at, true);
    line = juce::jlimit(41, getHeight() - 2, list.getY() + r.getY());
    repaint();
  }
  void itemDragExit(const SourceDetails&) override {
    over = false;
    onto = -1;
    repaint();
  }
  void itemDropped(const SourceDetails& d) override {
    const int target = onto;
    itemDragExit(d);
    Workshop& shop = pane.shop_;
    if (d.description.toString() == SoundButton::kDrag) {
      const auto* from = dynamic_cast<const SoundButton*>(d.sourceComponent.get());
      if (from == nullptr || target < 0 || target >= getNumRows()) return;
      // On one of several selected stops: all of them.
      const int id = stops[static_cast<size_t>(target)];
      const Selection& chosen = shop.selection();
      dropSoundOnStops(shop, *from, chosen.kind == Selection::Kind::Stops && chosen.has(id) ? chosen.stops : std::vector<int>{id});
      return;
    }
    if (d.description.toString() == SourcesPane::kDrag) {
      shop.add(pane.sources_.picked(), division, at < getNumRows() ? at : -1);
      return;
    }
    const std::vector<int> moved = shop.selection().stops;
    // The stop they land before, by name: places shift as they leave.
    int before = 0;
    for (int i = at; i < getNumRows() && before == 0; ++i)
      if (!shop.selection().has(stops[static_cast<size_t>(i)])) before = stops[static_cast<size_t>(i)];
    shop.edit([&](Composite& c) {
      for (const int id : moved) {
        int place = -1;
        if (before != 0) {
          place = 0;
          for (const Stop* s : c.stopsOf(division)) {
            if (s->id == before) break;
            if (s->id != id) ++place;
          }
        }
        c.moveStop(id, division, place);
      }
      return !moved.empty();
    });
  }

  StopsPane& pane;
  int division;
  std::vector<int> stops;
  juce::ListBox list;
  bool over = false;
  int at = 0, line = -1, onto = -1;
};

StopsPane::StopsPane(Workshop& w, SourcesPane& s) : shop_(w), sources_(s) {
  view_.setViewedComponent(&inside_, false);
  view_.setScrollBarsShown(false, true);
  addAndMakeVisible(view_);
  addManual_.setTooltip("Another manual, up to six");
  addManual_.onClick = [this] {
    shop_.edit([](Composite& c) { return c.addManual() != 0; });
  };
  inside_.addAndMakeVisible(addManual_);
  shop_.addChangeListener(this);
  rebuild();
}

StopsPane::~StopsPane() { shop_.removeChangeListener(this); }

void StopsPane::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); }

void StopsPane::rebuild() {
  const auto& divisions = shop_.composite().divisions;
  bool same = divisions.size() == columns_.size();
  for (size_t i = 0; same && i < divisions.size(); ++i) same = divisions[i].id == columns_[i]->division;
  if (!same) {
    columns_.clear();
    for (const Division& d : divisions) {
      columns_.push_back(std::make_unique<Column>(*this, d.id));
      inside_.addAndMakeVisible(*columns_.back());
    }
    place();
  }
  for (auto& c : columns_) c->refresh();
  addManual_.setVisible(shop_.composite().manuals() < 6);
}

void StopsPane::place() {
  const int count = static_cast<int>(columns_.size());
  if (count == 0) return;
  const int spare = addManual_.isVisible() || shop_.composite().manuals() < 6 ? 34 : 0;
  const int w = std::max(158, (view_.getWidth() - spare - 6 * (count + 1)) / count);
  const int whole = 6 + count * (w + 6) + spare;
  const int h = view_.getHeight() - (whole > view_.getWidth() ? view_.getScrollBarThickness() : 0);
  inside_.setSize(std::max(whole, view_.getWidth()), h);
  for (int i = 0; i < count; ++i) columns_[static_cast<size_t>(i)]->setBounds(6 + i * (w + 6), 6, w, h - 12);
  addManual_.setBounds(6 + count * (w + 6), 6, 28, 40);
}

void StopsPane::resized() {
  view_.setBounds(getLocalBounds());
  place();
}

void StopsPane::paint(juce::Graphics& g) { g.fillAll(kBack); }

// --- form ----------------------------------------------------------------

void Form::add(Row row) {
  if (!viewed_) {
    viewed_ = true;
    view_.setViewedComponent(&inside_, false);
    view_.setScrollBarsShown(true, false);
    addAndMakeVisible(view_);
  }
  for (auto& c : row.controls) inside_.addAndMakeVisible(*c);
  rows_.push_back(std::move(row));
}

void Form::clear() {
  rows_.clear();
  inside_.repaint();
}

void Form::heading(const juce::String& text) { add({text, true, false, 30, {}}); }
void Form::note(const juce::String& text, int lines) { add({text, false, true, 17 * lines + 5, {}}); }

juce::Component& Form::row(const juce::String& name, std::unique_ptr<juce::Component> control, int height) {
  juce::Component& c = *control;
  Row r{name, false, false, height, {}};
  r.controls.push_back(std::move(control));
  add(std::move(r));
  return c;
}

juce::Component& Form::wide(std::unique_ptr<juce::Component> control, int height) { return row({}, std::move(control), height); }

void Form::line(std::vector<std::unique_ptr<juce::Component>> controls, int height) {
  Row r{{}, false, false, height, std::move(controls)};
  add(std::move(r));
}

void Form::text(const juce::String& name, const juce::String& value, std::function<void(const juce::String&)> set) {
  auto e = std::make_unique<juce::TextEditor>();
  e->setText(value, false);
  e->setSelectAllWhenFocused(true);
  auto done = [p = e.get(), value, set = std::move(set)] {
    if (p->getText() != value) set(p->getText());
  };
  e->onFocusLost = done;
  e->onReturnKey = done;
  row(name, std::move(e));
}

void Form::fader(const juce::String& name, double value, double from, double to, double step, const juce::String& unit, std::function<void(double)> set) {
  auto s = std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
  s->setRange(from, to, step);
  s->setTextValueSuffix(unit);
  s->setTextBoxStyle(juce::Slider::TextBoxRight, false, 66, 22);
  s->setValue(value, juce::dontSendNotification);
  s->setDoubleClickReturnValue(true, 0.0);
  // A wheel over a long form scrolls the form.
  s->setScrollWheelEnabled(false);
  s->onValueChange = [p = s.get(), set = std::move(set)] { set(p->getValue()); };
  row(name, std::move(s));
}

void Form::choice(const juce::String& name, const juce::StringArray& items, int chosen, std::function<void(int)> set) {
  auto c = std::make_unique<juce::ComboBox>();
  c->addItemList(items, 1);
  c->setSelectedItemIndex(chosen, juce::dontSendNotification);
  c->onChange = [p = c.get(), set = std::move(set)] { set(p->getSelectedItemIndex()); };
  row(name, std::move(c));
}

void Form::tick(const juce::String& text, bool on, std::function<void(bool)> set, const juce::String& tip) { wide(look::tick(text, on, std::move(set), tip)); }

void Form::resized() {
  view_.setBounds(getLocalBounds());
  const int w = getWidth() - view_.getScrollBarThickness();
  int y = 4;
  const int names = std::min(110, w / 3);
  for (Row& r : rows_) {
    juce::Rectangle<int> at(8, y, w - 16, r.height);
    if (r.name.isNotEmpty() && !r.heading && !r.note) at.removeFromLeft(names);
    const int n = static_cast<int>(r.controls.size());
    for (int i = 0; i < n; ++i) r.controls[static_cast<size_t>(i)]->setBounds(at.getX() + at.getWidth() * i / n, y, at.getWidth() / n - (n > 1 ? 4 : 0), r.height);
    y += r.height + 5;
  }
  inside_.setSize(w, std::max(y, getHeight()));
}

void Form::paint(juce::Graphics& g) { g.fillAll(kPane); }

void Form::Inside::paint(juce::Graphics& g) {
  int y = 4;
  const int names = std::min(110, getWidth() / 3);
  for (const Row& r : form.rows_) {
    if (r.heading) {
      g.setColour(kLine);
      g.fillRect(8, y + r.height - 4, getWidth() - 16, 1);
      g.setColour(kText);
      g.setFont(font(15.0f, true));
      g.drawText(r.name, 8, y, getWidth() - 16, r.height - 5, juce::Justification::bottomLeft, true);
    } else if (r.note) {
      g.setColour(kDim);
      g.setFont(font(13.0f));
      g.drawFittedText(r.name, 8, y, getWidth() - 16, r.height, juce::Justification::topLeft, 6, 1.0f);
    } else if (r.name.isNotEmpty()) {
      g.setColour(kDim);
      g.setFont(font(13.5f));
      g.drawText(r.name, 8, y, names - 6, r.height, juce::Justification::centredLeft, true);
    }
    y += r.height + 5;
  }
}

// --- properties ----------------------------------------------------------

PropertiesPane::PropertiesPane(Workshop& w, SourcesPane& s) : shop_(w), sources_(s) {
  addAndMakeVisible(form_);
  shop_.addChangeListener(this);
  rebuild();
}

PropertiesPane::~PropertiesPane() { shop_.removeChangeListener(this); }

void PropertiesPane::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); }

// All that decides which rows are there. A fader's value is left out: the
// fader being dragged must not be rebuilt under the hand.
juce::String PropertiesPane::signature() const {
  const Selection& s = shop_.selection();
  const Composite& c = shop_.composite();
  juce::String t;
  t << static_cast<int>(s.kind) << ":" << s.id << "/" << c.packageId << "/" << static_cast<int>(shop_.shelf().size());
  if (s.kind == Selection::Kind::Stops) {
    for (const int id : s.stops) {
      t << "," << id;
      if (const Stop* stop = c.stop(id)) {
        t << str(stop->name) << str(stop->family) << stop->division << str(stop->footage);
        if (s.stops.size() == 1)
          for (const RankUse& u : stop->ranks) t << "r" << juce::String(u.rank) << "." << static_cast<int>(u.ranges.size()) << static_cast<int>(u.off);
        else
          for (const RankUse& u : stop->ranks) t << static_cast<int>(u.off);
      }
    }
    for (const Division& d : c.divisions) t << str(d.name);
  } else if (s.kind == Selection::Kind::Division) {
    if (const Division* d = c.division(s.id))
      t << str(d->name) << str(d->colour) << static_cast<int>(d->enclosed) << static_cast<int>(d->encloseAll) << static_cast<int>(d->tremulant)
        << static_cast<int>(c.divisions.size());
  } else if (s.kind == Selection::Kind::Composite) {
    const CompileReport& r = shop_.report();
    t << str(c.name) << c.sources.size() << shop_.file().getFullPathName() << r.stops << "," << r.ranks << "," << r.pipes << "," << r.samples << ","
      << static_cast<int>(r.warnings.size()) << "," << static_cast<int>(r.errors.size());
  }
  return t;
}

void PropertiesPane::rebuild() {
  const juce::String now = signature();
  if (now == shown_) return;
  shown_ = now;
  // The change may come from one of the controls about to go: they go once
  // its own callback is over.
  juce::MessageManager::callAsync([self = juce::Component::SafePointer<PropertiesPane>(this)] {
    if (self == nullptr) return;
    self->form_.clear();
    switch (self->shop_.selection().kind) {
      case Selection::Kind::Stops: self->showStops(); break;
      case Selection::Kind::Division: self->showDivision(); break;
      case Selection::Kind::Source: self->showSource(); break;
      case Selection::Kind::Composite: self->showComposite(); break;
    }
    self->form_.resized();
    self->form_.repaint();
    self->repaint();
  });
}

void PropertiesPane::showStops() {
  const Composite& c = shop_.composite();
  const std::vector<int> ids = shop_.selection().stops;
  const Stop* first = ids.empty() ? nullptr : c.stop(ids.front());
  if (first == nullptr) return;
  const int id = first->id;
  const bool one = ids.size() == 1;
  title_ = one ? "Stop" : juce::String(static_cast<int>(ids.size())) + " stops";
  const auto each = [this, ids](std::function<void(Stop&)> change, const juce::String& merge = {}) {
    shop_.edit(
        [&](Composite& now) {
          for (const int i : ids)
            if (Stop* s = now.stop(i)) change(*s);
          return true;
        },
        merge);
  };
  if (one) {
    form_.text("Name", str(first->name), [each](const juce::String& t) {
      each([&](Stop& s) {
        s.name = t.toStdString();
        if (const std::string f = footageIn(s.name); !f.empty()) s.footage = f;
      });
    });
    form_.text("Footage", str(first->footage), [each](const juce::String& t) { each([&](Stop& s) { s.footage = t.trim().trimCharactersAtEnd("'").toStdString(); }); });
  }
  juce::StringArray divisions;
  int in = -1;
  std::vector<int> divisionIds;
  for (const Division& d : c.divisions) {
    if (d.id == first->division) in = divisions.size();
    divisions.add(str(d.name));
    divisionIds.push_back(d.id);
  }
  form_.choice("Division", divisions, in, [this, ids, divisionIds](int i) {
    shop_.edit([&](Composite& now) {
      bool any = false;
      for (const int stop : ids) any = now.moveStop(stop, divisionIds[static_cast<size_t>(i)]) || any;
      return any;
    });
  });
  static const std::vector<std::string> families{"principal", "flute", "string", "reed", "mixture", "other"};
  const auto family = std::find(families.begin(), families.end(), first->family);
  form_.choice("Family", {"Principal", "Flute", "String", "Reed", "Mixture", "Other"}, static_cast<int>(family - families.begin()),
               [each](int i) { each([&](Stop& s) { s.family = families[static_cast<size_t>(i)]; }); });
  form_.fader("Level", first->levelDb, -24.0, 12.0, 0.1, " dB", [each, ids](double v) { each([&](Stop& s) { s.levelDb = v; }, "level" + juce::String(ids.front())); });
  form_.fader("Tuning", first->cents, -100.0, 100.0, 0.1, " ct", [each, ids](double v) { each([&](Stop& s) { s.cents = v; }, "cents" + juce::String(ids.front())); });

  if (one)
    form_.wide(soundButton(shop_, str(first->name), [id](const Composite& x) -> const Sound* {
      const Stop* s = x.stop(id);
      return s != nullptr ? &s->sound : nullptr;
    }, "sound.s" + juce::String(id) + "."));
  if (!c.groups.empty()) {
    juce::StringArray to{"That of its position"};
    int in = 0;
    for (size_t i = 0; i < c.groups.size(); ++i) {
      to.add(str(c.groups[i].name));
      if (!first->ranks.empty() && c.groups[i].id == first->ranks.front().group) in = static_cast<int>(i) + 1;
    }
    form_.choice("Perspective", to, in, [this, each](int i) {
      const auto& all = shop_.composite().groups;
      const int id = i > 0 && i <= static_cast<int>(all.size()) ? all[static_cast<size_t>(i - 1)].id : 0;
      each([&](Stop& s) {
        for (RankUse& u : s.ranks)
          if (!u.copied) u.group = id;
      });
    });
  }
  if (one)
    form_.wide(button("Listen and voice", [this, id] {
      if (onVoice) onVoice(id);
    }, "Loads this stop in the player and opens the Voice tab, with the level and tuning of each pipe. A double click on the stop does the same"));

  // The microphone positions these stops were recorded from: on where one of
  // their ranks from there plays.
  std::map<std::string, bool> from;
  std::map<int, Positions> known;
  for (const int i : ids)
    if (const Stop* s = c.stop(i))
      for (const RankUse& u : s->ranks) {
        const SourceOrgan* o = shop_.organ(u.source);
        const SourceRank* k = o != nullptr ? o->rank(u.rank) : nullptr;
        if (k == nullptr) continue;
        const std::string p = known.try_emplace(u.source, *o).first->second.of(*k);
        from[p] = from[p] || !u.off;
      }
  if (from.size() > 1) {
    form_.heading("Microphone positions");
    std::vector<std::unique_ptr<juce::Component>> line;
    size_t left = from.size();
    for (const auto& [p, on] : from) {
      line.push_back(look::tick(p.empty() ? juce::String("not named") : str(p), on, [this, ids, p = p](bool now) {
        if (shop_.edit([&](Composite& x) { return x.usePosition(shop_.shelf(), ids, p, now); })) return;
        shop_.tell("A stop keeps at least one position");
        shown_.clear();
        rebuild();
      }, "In these stops only. The Sound tab sets a position for a whole organ"));
      if (--left == 0 || line.size() == 3) {
        form_.line(std::move(line));
        line.clear();
      }
    }
  }

  if (one) {
    form_.heading(first->ranks.size() == 1 ? "Rank" : "Ranks");
    for (size_t i = 0; i < first->ranks.size(); ++i) {
      const RankUse& u = first->ranks[i];
      const SourceOrgan* o = shop_.organ(u.source);
      const SourceRank* k = o != nullptr ? o->rank(u.rank) : nullptr;
      const SourceRef* ref = c.source(u.source);
      form_.note((k != nullptr ? str(k->name) : "rank " + juce::String(u.rank)) + ", " + (ref != nullptr ? str(ref->name) : juce::String("?")), 1);
      if (k != nullptr) {
        juce::String about;
        about << k->pipes << " pipes, " << k->attacks << " attacks, " << k->releases << " releases";
        if (u.tremulantRank != 0 || k->sampledTremulant) about << ", tremulant recorded";
        form_.note(about, 1);
      }
      const auto part = [this, id, i](std::function<void(RankUse&)> change, const juce::String& merge) {
        shop_.edit(
            [&](Composite& now) {
              Stop* s = now.stop(id);
              if (s == nullptr || i >= s->ranks.size()) return false;
              change(s->ranks[i]);
              return true;
            },
            merge);
      };
      const juce::String key = juce::String(id) + "." + juce::String(static_cast<int>(i));
      if (first->ranks.size() > 1)
        form_.tick("Plays", !u.off, [part](bool on) { part([&](RankUse& r) { r.off = !on; }, {}); }, "Off, it is neither loaded nor played");
      form_.fader("Level", u.levelDb, -24.0, 12.0, 0.1, " dB", [part, key](double v) { part([&](RankUse& r) { r.levelDb = v; }, "rl" + key); });
      form_.fader("Tuning", u.cents, -100.0, 100.0, 0.1, " ct", [part, key](double v) { part([&](RankUse& r) { r.cents = v; }, "rc" + key); });
      form_.wide(soundButton(shop_, k != nullptr ? str(k->name) : juce::String("this rank"), [id, i](const Composite& x) -> const Sound* {
        const Stop* s = x.stop(id);
        return s != nullptr && i < s->ranks.size() ? &s->ranks[i].sound : nullptr;
      }, "sound.r" + key + ".", {id, static_cast<int>(i)}));
      if (u.copied)
        if (const SoundGroup* g = c.group(u.group)) form_.note("Copied for the perspective " + str(g->name), 1);
      if (first->ranks.size() > 1)
        form_.wide(button("Remove this rank", [this, id, i] {
          shop_.edit([&](Composite& now) {
            Stop* s = now.stop(id);
            if (s == nullptr || i >= s->ranks.size() || s->ranks.size() < 2) return false;
            s->ranks.erase(s->ranks.begin() + static_cast<std::ptrdiff_t>(i));
            return true;
          });
        }));
    }
    form_.wide(button("Add the rank selected in Sources", [this, id] {
      std::string error;
      for (const Pick& p : sources_.picked())
        if (p.what == Pick::What::Rank) shop_.edit([&](Composite& now) { return now.addRankTo(shop_.shelf(), id, p.source, p.id, error); });
      if (!error.empty()) shop_.tell(str(error));
    }, "Puts another rank under this stop: a double stop, or one more row of a mixture"));
  }

  form_.heading("From the same pipes");
  const auto derive = [this, ids](int semitones, const juce::String& name) {
    return button(name, [this, ids, semitones] {
      std::vector<int> made;
      std::string error;
      shop_.edit([&](Composite& now) {
        for (const int stop : ids)
          if (const int n = now.deriveStop(shop_.shelf(), stop, semitones, {}, error)) made.push_back(n);
        return !made.empty();
      });
      if (!error.empty()) shop_.tell(str(error));
      if (!made.empty()) shop_.select({Selection::Kind::Stops, 0, made});
    });
  };
  std::vector<std::unique_ptr<juce::Component>> parts;
  parts.push_back(derive(-12, "Octave lower"));
  parts.push_back(derive(12, "Octave higher"));
  parts.push_back(derive(19, "Twelfth"));
  form_.line(std::move(parts));
  form_.wide(button(one ? "Remove the stop" : "Remove these stops", [this, ids] {
    shop_.edit([&](Composite& now) {
      bool any = false;
      for (const int stop : ids) any = now.removeStop(stop) || any;
      return any;
    });
  }));
}

void PropertiesPane::showDivision() {
  const Composite& c = shop_.composite();
  const Division* d = c.division(shop_.selection().id);
  if (d == nullptr) return;
  title_ = "Division";
  const int id = d->id;
  const auto set = [this, id](std::function<void(Division&)> change, const juce::String& merge = {}) {
    shop_.edit(
        [&](Composite& now) {
          Division* x = now.division(id);
          if (x == nullptr) return false;
          change(*x);
          return true;
        },
        merge);
  };
  form_.text("Name", str(d->name), [set](const juce::String& t) { set([&](Division& x) { x.name = t.toStdString(); }); });
  form_.row("Colour", std::make_unique<Swatches>(d->colour, [set](const std::string& hex) { set([&](Division& x) { x.colour = hex; }); }), 48);
  form_.fader("Level", d->levelDb, -24.0, 12.0, 0.1, " dB", [set, id](double v) { set([&](Division& x) { x.levelDb = v; }, "dl" + juce::String(id)); });
  form_.fader("Tuning", d->cents, -100.0, 100.0, 0.1, " ct", [set, id](double v) { set([&](Division& x) { x.cents = v; }, "dc" + juce::String(id)); });
  form_.wide(soundButton(shop_, str(d->name), [id](const Composite& x) -> const Sound* {
    const Division* its = x.division(id);
    return its != nullptr ? &its->sound : nullptr;
  }, "sound.d" + juce::String(id) + "."));
  form_.choice("Keys", {"30", "32", "49", "54", "56", "58", "61"},
               juce::StringArray{"30", "32", "49", "54", "56", "58", "61"}.indexOf(juce::String(d->keys)), [set](int i) {
                 static constexpr int keys[] = {30, 32, 49, 54, 56, 58, 61};
                 set([&](Division& x) { x.keys = keys[i]; });
               });
  form_.heading("Swell and tremulant");
  form_.tick("Swell shoe for its enclosed ranks", d->enclosed, [set](bool on) { set([&](Division& x) { x.enclosed = on; }); },
             "The ranks recorded in a swell box answer this division's shoe, with their own box's filter");
  form_.tick("Every rank in the box", d->encloseAll, [set](bool on) { set([&](Division& x) { x.encloseAll = on; if (on) x.enclosed = true; }); },
             "Ranks with no box of their own get a standard one");
  form_.tick("Tremulant", d->tremulant, [set](bool on) { set([&](Division& x) { x.tremulant = on; }); });
  if (!d->pedal && c.divisions.back().id == id && c.manuals() > 1) {
    form_.heading("Manual");
    form_.wide(button("Remove this manual and its stops", [this, id] { shop_.edit([&](Composite& now) { return now.removeManual(id); }); }));
  }
}

void PropertiesPane::showSource() {
  const Composite& c = shop_.composite();
  const SourceRef* r = c.source(shop_.selection().id);
  if (r == nullptr) return;
  title_ = "Source";
  const int id = r->id;
  const SourceOrgan* o = shop_.organ(id);
  form_.note(str(r->name), 2);
  form_.note(str(r->format) + ". " + str(r->path), 4);
  if (o != nullptr) {
    juce::String about;
    about << static_cast<int>(o->stops.size()) << " stops, " << static_cast<int>(o->ranks.size()) << " ranks, " << o->samples << " samples";
    if (o->encryptedSamples > 0) about << "; " << o->encryptedSamples << " encrypted";
    form_.note(about, 2);
  } else {
    form_.note("The definition is not where it was. Its stops stay in the composite until it is found again.", 3);
  }
  const auto set = [this, id](std::function<void(SourceRef&)> change, const juce::String& merge) {
    shop_.edit(
        [&](Composite& now) {
          SourceRef* x = now.source(id);
          if (x == nullptr) return false;
          change(*x);
          return true;
        },
        merge);
  };
  form_.heading("All its ranks");
  form_.fader("Level", r->levelDb, -24.0, 12.0, 0.1, " dB", [set, id](double v) { set([&](SourceRef& x) { x.levelDb = v; }, "sl" + juce::String(id)); });
  form_.fader("Tuning", r->cents, -100.0, 100.0, 0.1, " ct", [set, id](double v) { set([&](SourceRef& x) { x.cents = v; }, "sc" + juce::String(id)); });
  form_.wide(button("Add every stop to the composite", [this, id] { shop_.add({{Pick::What::Organ, id, 0}}); },
                    "Pedal to pedal and the manuals in their order; manuals are added when the organ has more"));
  if (o != nullptr) {
    form_.heading("Packages");
    for (const SourcePackage& p : o->packages)
      form_.note(juce::String(p.id).paddedLeft('0', 6) + "  " + str(p.name) + ", " + juce::String(p.samples) + " samples", 2);
  }
  form_.heading("Source");
  form_.wide(button("Remove it with all its stops", [this, id] { shop_.edit([&](Composite& now) { return now.removeSource(id); }); }));
}

void PropertiesPane::showComposite() {
  const Composite& c = shop_.composite();
  const CompileReport& r = shop_.report();
  title_ = "Composite";
  form_.text("Name", str(c.name), [this](const juce::String& t) {
    if (t.trim().isEmpty()) return;
    shop_.edit([&](Composite& now) {
      now.name = t.trim().toStdString();
      return true;
    });
  });
  if (shop_.file() != juce::File()) form_.note(shop_.file().getFullPathName(), 3);
  form_.heading("Contents");
  juce::String about;
  about << r.stops << " stops, " << r.ranks << " ranks, " << r.pipes << " pipes, " << r.samples << " samples";
  form_.note(about, 2);
  if (r.sampleBytes > 0) form_.note(juce::File::descriptionOfSizeInBytes(r.sampleBytes) + " of samples on disk", 1);
  if (r.leftOut > 0) form_.note(juce::String(r.leftOut) + " controls do not fit on the page: a smaller size or a larger page has room for them", 3);
  if (!r.packages.empty()) {
    form_.heading("Packages");
    bool absent = false;
    for (const auto& p : r.packages) {
      const juce::String where = p.id == 0 || !p.folder.empty() ? "" : !p.archive.empty() ? " (in its archives)" : " (not found)";
      form_.note((p.id != 0 ? juce::String(p.id).paddedLeft('0', 6) + "  " : juce::String()) + str(p.name) + where, 2);
      absent = absent || where == " (not found)";
    }
    if (absent)
      form_.wide(button("Folder with organs...", [this] {
        if (onFolder) onFolder();
      }, "Masterpiece looks in it for these packages, installed or still in their archives"));
  }
  if (!r.errors.empty() || !r.warnings.empty()) {
    form_.heading("To look at");
    int shown = 0;
    for (const auto* list : {&r.errors, &r.warnings})
      for (const std::string& line : *list)
        if (shown++ < 20) form_.note(str(line), 3);
  }
}

void PropertiesPane::resized() { form_.setBounds(getLocalBounds().withTrimmedTop(28)); }

void PropertiesPane::paint(juce::Graphics& g) {
  g.fillAll(kPane);
  title(g, getLocalBounds().removeFromTop(28), title_);
}

// --- couplers ------------------------------------------------------------

CouplersPane::CouplersPane(Workshop& w) : shop_(w) {
  view_.setViewedComponent(&inside_, false);
  addAndMakeVisible(view_);
  const std::pair<const char*, CouplerGroup> groups[] = {{"All 16'", CouplerGroup::All16}, {"All 8'", CouplerGroup::All8}, {"All 4'", CouplerGroup::All4},
                                                         {"To pedal", CouplerGroup::ToPedal}, {"Between manuals", CouplerGroup::BetweenManuals},
                                                         {"Unison off", CouplerGroup::UnisonOff}, {"Bass and melody", CouplerGroup::BassMelody}};
  for (const auto& [name, group] : groups) {
    auto b = std::make_unique<juce::TextButton>(name);
    b->setTooltip("Switches the whole group on, or off when all of it is on");
    b->onClick = [this, group = group] {
      shop_.edit([&](Composite& c) {
        // On, unless that changes nothing.
        const auto before = c.couplers();
        c.tick(group, true);
        const auto after = c.couplers();
        bool any = false;
        for (size_t i = 0; i < before.size(); ++i) any = any || before[i].on != after[i].on;
        if (!any) c.tick(group, false);
        return true;
      });
    };
    addAndMakeVisible(*b);
    groups_.push_back(std::move(b));
  }
  shop_.addChangeListener(this);
  rebuild();
}

CouplersPane::~CouplersPane() { shop_.removeChangeListener(this); }

void CouplersPane::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); }

void CouplersPane::rebuild() {
  const Composite& c = shop_.composite();
  const std::vector<Coupler> all = c.couplers();
  juce::String now;
  for (const Division& d : c.divisions) now << d.id << str(d.name) << "|";
  if (now != shown_) {
    shown_ = now;
    ticks_.clear();
    std::map<int, int> place;
    for (size_t i = 0; i < c.divisions.size(); ++i) place[c.divisions[i].id] = static_cast<int>(i);
    for (const Coupler& k : all) {
      Tick t{k.id(), place[k.from], place[k.to], k.shift < 0 ? 0 : k.shift > 0 ? 2 : 1, nullptr};
      juce::String text = k.shift < 0 ? "16" : k.shift > 0 ? "4" : "8";
      if (k.kind == Coupler::Kind::UnisonOff) text = "off";
      if (k.kind == Coupler::Kind::Bass || k.kind == Coupler::Kind::Melody) {
        text = str(k.name);
        t.row = -1;
        t.part = k.kind == Coupler::Kind::Bass ? 0 : 1;
      }
      t.button = std::make_unique<juce::ToggleButton>(text);
      t.button->setTooltip(str(k.name));
      t.button->onClick = [this, k, b = t.button.get()] {
        shop_.edit([&](Composite& x) {
          x.tick(k, b->getToggleState());
          return true;
        });
      };
      inside_.addAndMakeVisible(*t.button);
      ticks_.push_back(std::move(t));
    }
    resized();
  }
  for (const Coupler& k : all)
    for (Tick& t : ticks_)
      if (t.id == k.id()) t.button->setToggleState(k.on, juce::dontSendNotification);
  repaint();
}

void CouplersPane::resized() {
  auto r = getLocalBounds().reduced(10);
  auto top = r.removeFromTop(28);
  const int w = top.getWidth() / static_cast<int>(groups_.size());
  for (auto& b : groups_) b->setBounds(top.removeFromLeft(w).reduced(2, 0));
  r.removeFromTop(38);
  r.removeFromLeft(120);
  grid_ = r;
  const int n = std::max<int>(1, static_cast<int>(shop_.composite().divisions.size()));
  view_.setBounds(r);
  const int cell = std::max(150, (r.getWidth() - view_.getScrollBarThickness()) / n);
  constexpr int kRow = 34;
  inside_.setSize(cell * n, n * kRow + 50);
  for (Tick& t : ticks_) {
    if (t.row < 0) t.button->setBounds(t.part * 230, n * kRow + 14, 224, 26);
    else t.button->setBounds(t.column * cell + t.part * 48, t.row * kRow + 4, 48, 26);
  }
}

void CouplersPane::paint(juce::Graphics& g) {
  g.fillAll(kPane);
  const auto& divisions = shop_.composite().divisions;
  if (divisions.empty()) return;
  const int cell = inside_.getWidth() / static_cast<int>(divisions.size());
  g.setFont(font(13.5f, true));
  g.setColour(kDim);
  g.drawText("Keys of", grid_.getX() - 116, grid_.getY() - 26, 110, 20, juce::Justification::centredLeft);
  for (size_t i = 0; i < divisions.size(); ++i) {
    const int x = grid_.getX() + static_cast<int>(i) * cell - view_.getViewPositionX();
    g.setColour(colourOf(divisions[i].colour).brighter(0.4f));
    if (x > grid_.getX() - cell / 2) g.drawText("sound " + str(divisions[i].name), x, grid_.getY() - 26, cell - 6, 20, juce::Justification::centredLeft, true);
    g.drawText(str(divisions[i].name), grid_.getX() - 116, grid_.getY() + static_cast<int>(i) * 34 + 6 - view_.getViewPositionY(), 110, 22,
               juce::Justification::centredLeft, true);
  }
}

// --- tremulants and enclosures -------------------------------------------

SwellPane::SwellPane(Workshop& w) : shop_(w) {
  addAndMakeVisible(form_);
  shop_.addChangeListener(this);
  rebuild();
}
SwellPane::~SwellPane() { shop_.removeChangeListener(this); }
void SwellPane::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); }

void SwellPane::rebuild() {
  const Composite& c = shop_.composite();
  juce::String now;
  now << static_cast<int>(c.generalTremulant) << static_cast<int>(c.generalSwell) << static_cast<int>(c.windAsRecorded) << static_cast<int>(c.pistons.crescendo);
  for (const Division& d : c.divisions) now << "|" << str(d.name) << static_cast<int>(d.tremulant) << static_cast<int>(d.enclosed) << static_cast<int>(d.encloseAll);
  if (now == shown_) return;
  shown_ = now;
  juce::MessageManager::callAsync([self = juce::Component::SafePointer<SwellPane>(this)] {
    if (self == nullptr) return;
    Workshop& shop = self->shop_;
    Form& f = self->form_;
    const Composite& composite = shop.composite();
    const auto whole = [&shop](bool Composite::* field) {
      return [&shop, field](bool on) {
        shop.edit([&](Composite& x) {
          x.*field = on;
          return true;
        });
      };
    };
    f.clear();
    f.heading("Whole organ");
    f.tick("General tremulant", composite.generalTremulant, whole(&Composite::generalTremulant));
    f.tick("General swell shoe over every rank", composite.generalSwell, whole(&Composite::generalSwell));
    f.tick("Crescendo shoe", composite.pistons.crescendo, [&shop](bool on) {
      shop.edit([&](Composite& x) {
        x.pistons.crescendo = on;
        return true;
      });
    });
    f.tick("Wind as recorded in each source", composite.windAsRecorded, whole(&Composite::windAsRecorded),
           "Off, every rank stands on one steady wind; on, each keeps the wind model of its organ");
    for (const Division& d : composite.divisions) {
      f.heading(str(d.name));
      const auto part = [&shop, id = d.id](bool Division::* field) {
        return [&shop, id, field](bool on) {
          shop.edit([&](Composite& x) {
            Division* division = x.division(id);
            if (division == nullptr) return false;
            division->*field = on;
            if (on && field == &Division::encloseAll) division->enclosed = true;
            return true;
          });
        };
      };
      std::vector<std::unique_ptr<juce::Component>> line;
      line.push_back(tick("Tremulant", d.tremulant, part(&Division::tremulant)));
      line.push_back(tick("Swell shoe", d.enclosed, part(&Division::enclosed)));
      line.push_back(tick("Every rank in the box", d.encloseAll, part(&Division::encloseAll)));
      f.line(std::move(line));
    }
    f.resized();
  });
}

// --- combinations --------------------------------------------------------

PistonsPane::PistonsPane(Workshop& w) : shop_(w) {
  addAndMakeVisible(form_);
  shop_.addChangeListener(this);
  rebuild();
}
PistonsPane::~PistonsPane() { shop_.removeChangeListener(this); }
void PistonsPane::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); }

void PistonsPane::rebuild() {
  const Pistons& p = shop_.composite().pistons;
  juce::String now;
  // Built once per composite: its own controls hold what they set.
  now << shop_.composite().packageId << static_cast<int>(p.cancel) << static_cast<int>(p.set) << static_cast<int>(p.sequencer) << static_cast<int>(p.reversibles)
      << static_cast<int>(p.tutti);
  if (now == shown_) return;
  shown_ = now;
  juce::MessageManager::callAsync([self = juce::Component::SafePointer<PistonsPane>(this)] {
    if (self == nullptr) return;
    Workshop& shop = self->shop_;
    Form& f = self->form_;
    const Pistons& q = shop.composite().pistons;
    const auto number = [&shop](int Pistons::* field, const char* merge) {
      return [&shop, field, merge](double v) {
        shop.edit(
            [&](Composite& c) {
              c.pistons.*field = juce::roundToInt(v);
              return true;
            },
            merge);
      };
    };
    const auto flag = [&shop](bool Pistons::* field) {
      return [&shop, field](bool on) {
        shop.edit([&](Composite& c) {
          c.pistons.*field = on;
          return true;
        });
      };
    };
    f.clear();
    f.heading("Pistons");
    f.fader("Generals", q.generals, 0, 100, 1, "", number(&Pistons::generals, "generals"));
    f.fader("Divisionals", q.divisionals, 0, 20, 1, "", number(&Pistons::divisionals, "divisionals"));
    f.note("Divisionals are for each division. Every piston is empty at first: draw stops, hold Set and press it.", 2);
    f.tick("Generals and setter on the console", q.drawn, flag(&Pistons::drawn), "Without, they are in Masterpiece's Combinations window");
    f.tick("Set", q.set, flag(&Pistons::set));
    f.tick("General cancel", q.cancel, flag(&Pistons::cancel));
    f.tick("Previous and Next", q.sequencer, flag(&Pistons::sequencer));
    f.tick("Reversible pistons, manual to pedal", q.reversibles, flag(&Pistons::reversibles));
    f.tick("Tutti", q.tutti, flag(&Pistons::tutti), "Principals, mixtures and reeds with the unison couplers");
    f.resized();
  });
}

// --- console -------------------------------------------------------------

CommonPane::CommonPane(Workshop& w) : shop_(w) {
  addAndMakeVisible(form_);
  shop_.addChangeListener(this);
  rebuild();
}
CommonPane::~CommonPane() { shop_.removeChangeListener(this); }
void CommonPane::changeListenerCallback(juce::ChangeBroadcaster*) { rebuild(); }

const OwnTuning& CommonPane::ownOf(int source) {
  static const OwnTuning none;
  const SourceOrgan* o = shop_.organ(source);
  if (o == nullptr) return none;
  const auto it = own_.find(o);
  return it != own_.end() ? it->second : own_.emplace(o, ownTuning(*o)).first->second;
}

void CommonPane::rebuild() {
  const Composite& c = shop_.composite();
  juce::String now;
  now << str(c.tuning.temperament) << c.tuning.pitchHz << static_cast<int>(c.tuning.eachPitch) << str(c.console.order)
      << static_cast<int>(c.windAsRecorded) << static_cast<int>(c.stops.size()) << str(c.console.style);
  for (const SourceRef& s : c.sources)
    now << "|" << s.id << str(s.name) << s.pitchHz << static_cast<int>(s.samplePitch) << static_cast<int>(shop_.organ(s.id) != nullptr);
  if (now == shown_) return;
  shown_ = now;
  juce::MessageManager::callAsync([self = juce::Component::SafePointer<CommonPane>(this)] {
    if (self != nullptr) self->fill();
  });
}

void CommonPane::openTemperament() {
  chooser_ = std::make_unique<juce::FileChooser>("A temperament file", juce::File(), "*.scl;*.Temperament_Hauptwerk_xml;*.xml");
  chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this](const juce::FileChooser& f) {
    if (f.getResult() == juce::File()) {
      shown_.clear();  // the list goes back to what it was
      rebuild();
      return;
    }
    Tuning read;
    std::string error;
    if (!readTemperament(f.getResult().getFullPathName().toStdString(), read, error)) {
      shop_.tell(str(error));
      shown_.clear();
      rebuild();
      return;
    }
    shop_.edit([&](Composite& x) {
      x.tuning.temperament = read.temperament;
      x.tuning.offsets = read.offsets;
      return true;
    });
  });
}

void CommonPane::fill() {
  const Composite& c = shop_.composite();
  Form& f = form_;
  const auto tuned = [this](std::function<void(Tuning&)> change) {
    shop_.edit([&](Composite& x) {
      const Tuning before = x.tuning;
      change(x.tuning);
      return x.tuning != before;
    });
  };
  f.clear();
  f.heading("Tuning");
  const auto names = temperamentNames();
  juce::StringArray temperaments{"As each organ states", "As each organ was recorded"};
  int chosen = c.tuning.temperament.empty() ? 0 : c.tuning.temperament == Tuning::kRecorded ? 1 : -1;
  for (const std::string& n : names) {
    if (n == c.tuning.temperament && c.tuning.offsets.empty()) chosen = temperaments.size();
    temperaments.add(str(n));
  }
  if (chosen < 0) {
    chosen = temperaments.size();
    temperaments.add(str(c.tuning.temperament));
  }
  const int fromFile = temperaments.size();
  temperaments.add("From a file...");
  f.choice("Temperament", temperaments, chosen, [this, tuned, names, fromFile](int i) {
    if (i == fromFile) return openTemperament();
    if (i >= 2 && i - 2 >= static_cast<int>(names.size())) return;
    tuned([&](Tuning& t) {
      t.offsets.clear();
      t.temperament = i == 0 ? std::string() : i == 1 ? Tuning::kRecorded : names[static_cast<size_t>(i - 2)];
    });
  });
  static constexpr double kPitches[] = {392, 415, 430, 435, 440, 442, 448, 466};
  juce::String first = "As the first organ";
  if (!c.sources.empty()) {
    const SourceRef& s = c.sources.front();
    const double hz = s.pitchHz > 0.0 ? s.pitchHz : ownOf(s.id).pitchHz;
    first = "As " + str(s.name) + ", A = " + juce::String(hz > 0.0 ? hz : 440.0, 1) + " Hz";
  }
  juce::StringArray pitches{first, "Each organ at its own"};
  int pitch = c.tuning.eachPitch ? 1 : c.tuning.pitchHz > 0.0 ? -1 : 0;
  for (const double hz : kPitches) {
    if (pitch < 0 && std::abs(hz - c.tuning.pitchHz) < 0.05) pitch = pitches.size();
    pitches.add("A = " + juce::String(hz, 0) + " Hz");
  }
  if (pitch < 0) {
    pitch = pitches.size();
    pitches.add("A = " + juce::String(c.tuning.pitchHz, 1) + " Hz");
  }
  f.choice("Pitch", pitches, pitch, [tuned](int i) {
    if (i >= 2 + static_cast<int>(std::size(kPitches))) return;
    tuned([&](Tuning& t) {
      t.eachPitch = i == 1;
      t.pitchHz = i >= 2 ? kPitches[i - 2] : 0.0;
    });
  });
  if (!c.tuning.eachPitch)
    f.text("Another A, in Hz", c.tuning.pitchHz > 0.0 ? juce::String(c.tuning.pitchHz, 1) : juce::String(), [tuned](const juce::String& t) {
      const double hz = t.replaceCharacter(',', '.').getDoubleValue();
      if (t.trim().isEmpty() || (hz >= 200.0 && hz <= 900.0)) tuned([&](Tuning& x) { x.pitchHz = hz; });
    });

  for (const SourceRef& s : c.sources) {
    f.heading(str(s.name));
    const OwnTuning& own = ownOf(s.id);
    const auto set = [this, id = s.id](std::function<void(SourceRef&)> change, const juce::String& merge = {}) {
      shop_.edit(
          [&](Composite& x) {
            SourceRef* r = x.source(id);
            if (r == nullptr) return false;
            change(*r);
            return true;
          },
          merge);
    };
    juce::String says = own.pitchHz > 0.0 ? (own.stated ? "States A = " : "Recorded at A = ") + juce::String(own.pitchHz, 1) + " Hz"
                                          : juce::String("States no pitch");
    if (!own.temperament.empty()) says << ", " << str(own.temperament);
    f.note(says);
    f.text("Recorded at A, in Hz", s.pitchHz > 0.0 ? juce::String(s.pitchHz, 1) : juce::String(), [set](const juce::String& t) {
      const double hz = t.replaceCharacter(',', '.').getDoubleValue();
      if (t.trim().isEmpty() || (hz >= 200.0 && hz <= 900.0)) set([&](SourceRef& r) { r.pitchHz = hz; });
    });
    f.fader("Level", s.levelDb, -24.0, 12.0, 0.1, " dB", [set, id = s.id](double v) { set([&](SourceRef& r) { r.levelDb = v; }, "sl" + juce::String(id)); });
    f.fader("Tuning", s.cents, -100.0, 100.0, 0.1, " ct", [set, id = s.id](double v) { set([&](SourceRef& r) { r.cents = v; }, "sc" + juce::String(id)); });
    if (const SourceOrgan* o = shop_.organ(s.id); o != nullptr && o->format == "GrandOrgue")
      f.tick("Tune by the pitch written in the samples", s.samplePitch, [set](bool on) { set([&](SourceRef& r) { r.samplePitch = on; }); },
             "For sample files that carry their pitch: each pipe is tuned exactly. Off, a pipe plays as recorded and moves with the temperament");
  }

  f.heading("Controls");
  f.wide(button("Best controls for " + juce::String(static_cast<int>(c.stops.size())) + " stops",
                [this] {
                  const auto seen = shop_.report().layout.perspectives;
                  shop_.edit([&](Composite& x) {
                    const std::string style = fittingStyle(x, seen);
                    if (x.console.style == style && x.console.couplers == style && x.console.size == 0) return false;
                    x.console.style = x.console.couplers = style;
                    x.console.size = 0;
                    return true;
                  });
                },
                "Carved drawknobs while every stop has room for one, round knobs for the large consoles"));
  f.choice("Stops in the order", {"of their organs", "of pitch and family"}, c.console.order == "pitch" ? 1 : 0, [this](int i) {
    shop_.edit([&](Composite& x) {
      x.console.order = i == 1 ? "pitch" : "source";
      return true;
    });
  });
  f.wide(button("Names in capitals to small letters", [this] { shop_.edit([](Composite& x) { return x.evenNames(); }); }, "VOIX HUMAINE becomes Voix humaine"));
  f.heading("Wind");
  f.tick("Wind as recorded in each source", c.windAsRecorded,
         [this](bool on) {
           shop_.edit([&](Composite& x) {
             x.windAsRecorded = on;
             return true;
           });
         },
         "Off, every rank stands on one steady wind; on, each keeps the wind model of its organ");
  f.resized();
}

ConsolePane::ConsolePane(Workshop& w) : shop_(w) {
  view_.setViewedComponent(&page_, false);
  whole_.setToggleState(true, juce::dontSendNotification);
  whole_.onClick = [this] { place(); };
  lit_.onClick = [this] { shop_.showOn(lit_.getToggleState()); };
  flow_.setTooltip("Every stop dragged to a place of its own goes back to its order");
  flow_.onClick = [this] {
    shop_.edit([](Composite& c) {
      bool any = false;
      for (Stop& s : c.stops) {
        any = any || s.cellX >= 0;
        s.cellX = s.cellY = -1;
      }
      return any;
    });
  };
  for (juce::Component* c : std::initializer_list<juce::Component*>{&view_, &lit_, &whole_, &flow_}) addAndMakeVisible(c);
  shop_.addChangeListener(this);
}

ConsolePane::~ConsolePane() { shop_.removeChangeListener(this); }

void ConsolePane::changeListenerCallback(juce::ChangeBroadcaster*) { place(); }

void ConsolePane::place() {
  const juce::Image& page = shop_.page();
  if (page.isNull()) return;
  const float fit = std::min(static_cast<float>(view_.getWidth()) / static_cast<float>(page.getWidth()),
                             static_cast<float>(view_.getHeight()) / static_cast<float>(page.getHeight()));
  const float scale = whole_.getToggleState() ? std::min(1.0f, fit) : 1.0f;
  page_.setSize(juce::roundToInt(static_cast<float>(page.getWidth()) * scale), juce::roundToInt(static_cast<float>(page.getHeight()) * scale));
  page_.repaint();
}

void ConsolePane::resized() {
  auto r = getLocalBounds();
  auto top = r.removeFromTop(32).reduced(8, 3);
  whole_.setBounds(top.removeFromLeft(140));
  lit_.setBounds(top.removeFromLeft(130));
  flow_.setBounds(top.removeFromRight(150));
  view_.setBounds(r);
  place();
}

void ConsolePane::paint(juce::Graphics& g) {
  g.fillAll(kBack);
  g.setColour(kDim);
  g.setFont(font(13.0f));
  g.drawText("Drag a stop to another place, or onto another division", getLocalBounds().removeFromTop(32).withTrimmedLeft(290).withTrimmedRight(170),
             juce::Justification::centredLeft, true);
}

float ConsolePane::Page::scale() const {
  return shop.page().isValid() ? static_cast<float>(getWidth()) / static_cast<float>(shop.page().getWidth()) : 1.0f;
}

const Control* ConsolePane::Page::at(juce::Point<float> p) const {
  const juce::Point<int> q = (p / scale()).toInt();
  for (const Control& c : shop.report().layout.controls)
    if (q.x >= c.box.x && q.y >= c.box.y && q.x < c.box.right() && q.y < c.box.bottom()) return &c;
  return nullptr;
}

void ConsolePane::Page::paint(juce::Graphics& g) {
  if (shop.page().isNull()) return;
  g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
  g.drawImage(shop.page(), getLocalBounds().toFloat());
  const float k = scale();
  const auto box = [&](const Box& b) {
    return juce::Rectangle<float>(static_cast<float>(b.x) * k, static_cast<float>(b.y) * k, static_cast<float>(b.w) * k, static_cast<float>(b.h) * k);
  };
  if (shop.selection().kind == Selection::Kind::Stops) {
    g.setColour(kAccent);
    for (const Control& c : shop.report().layout.controls)
      if (c.what == Control::What::Stop && shop.selection().has(c.ref)) g.drawRoundedRectangle(box(c.box).expanded(1.0f), 4.0f, 2.0f);
  }
  if (dragged == 0) return;
  for (const Control& c : shop.report().layout.controls)
    if (c.what == Control::What::Stop && c.ref == dragged) {
      const auto moved = box(c.box).translated(static_cast<float>(now.x - grip.x), static_cast<float>(now.y - grip.y));
      g.setOpacity(0.8f);
      g.drawImage(shop.page().getClippedImage({c.box.x, c.box.y, c.box.w, c.box.h}), moved);
    }
}

void ConsolePane::Page::mouseDown(const juce::MouseEvent& e) {
  const Control* c = at(e.position);
  if (c == nullptr || c->what != Control::What::Stop) return;
  Selection s{Selection::Kind::Stops, 0, {c->ref}};
  if (e.mods.isShiftDown() || e.mods.isCommandDown()) {
    s = shop.selection();
    if (s.kind != Selection::Kind::Stops) s = {Selection::Kind::Stops, 0, {}};
    if (s.has(c->ref)) std::erase(s.stops, c->ref);
    else s.stops.push_back(c->ref);
  }
  shop.select(std::move(s));
  grip = now = e.getPosition();
}

void ConsolePane::Page::mouseDrag(const juce::MouseEvent& e) {
  if (dragged == 0 && e.getDistanceFromDragStart() > 5)
    if (const Control* c = at(e.mouseDownPosition); c != nullptr && c->what == Control::What::Stop) dragged = c->ref;
  now = e.getPosition();
  if (dragged != 0) repaint();
}

void ConsolePane::Page::mouseUp(const juce::MouseEvent& e) {
  if (dragged == 0) return;
  const int stop = std::exchange(dragged, 0);
  repaint();
  const ConsoleLayout& layout = shop.report().layout;
  const juce::Point<int> p = (e.position / scale()).toInt();
  const Control* own = nullptr;
  for (const Control& c : layout.controls)
    if (c.what == Control::What::Stop && c.ref == stop) own = &c;
  if (own == nullptr) return;
  // The panel it was let go on, and the stops already there: their lines and
  // columns are the panel's grid.
  const Block* panel = nullptr;
  for (const Block& b : layout.blocks)
    if (p.x >= b.box.x && p.y >= b.box.y && p.x < b.box.right() && p.y < b.box.bottom()) panel = &b;
  if (panel == nullptr) return;
  std::set<int> xs, ys;
  int division = 0;
  for (const Control& c : layout.controls)
    if (c.what == Control::What::Stop && c.box.inside(panel->box)) {
      xs.insert(c.box.x);
      ys.insert(c.box.y);
      division = c.division;
    }
  if (division == 0) return;
  if (division != own->division) {
    shop.edit([&](Composite& c) {
      if (Stop* s = c.stop(stop)) s->cellX = s->cellY = -1;
      return c.moveStop(stop, division);
    });
    return;
  }
  const auto cell = [](const std::set<int>& starts, int size, int at) {
    const std::vector<int> v(starts.begin(), starts.end());
    int step = size;
    for (size_t i = 1; i < v.size(); ++i) step = i == 1 ? v[i] - v[i - 1] : std::min(step, v[i] - v[i - 1]);
    return std::max(0, (at - v.front()) / std::max(1, step));
  };
  const int x = cell(xs, own->box.w, p.x), y = cell(ys, own->box.h, p.y);
  shop.edit([&](Composite& c) {
    Stop* s = c.stop(stop);
    if (s == nullptr) return false;
    // Whoever was put there by hand gives way.
    for (Stop& other : c.stops)
      if (other.division == s->division && other.id != stop && other.cellX == x && other.cellY == y) other.cellX = other.cellY = -1;
    s->cellX = x;
    s->cellY = y;
    return true;
  });
}

void ConsolePane::Page::mouseMove(const juce::MouseEvent& e) {
  const Control* c = at(e.position);
  setTooltip(c == nullptr ? juce::String() : str(c->label) + (c->footage.empty() ? juce::String() : " " + footageText(c->footage)));
}

}  // namespace composite
