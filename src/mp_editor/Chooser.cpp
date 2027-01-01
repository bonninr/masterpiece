#include "Chooser.h"

#include "Catalogue.h"
#include "Editor.h"

#include "../mp_audio/OrganExtension.h"
#include "../mp_composite/blend/Choose.h"
#include "../mp_ui/TextRoom.h"

#include <algorithm>
#include <set>

namespace mp::editor {

namespace {

juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }

constexpr const char* kFamilies[] = {"principal", "flute", "string", "reed", "mixture", "other"};

juce::String joined(const juce::String& a, const juce::String& b) { return a.isEmpty() || b.isEmpty() ? a + b : a + ", " + b; }

}  // namespace

Chooser::Chooser(Editor& editor, What what, Memory& memory, std::function<void()> back) : editor_(editor), what_(what), memory_(memory) {
  setWantsKeyboardFocus(true);
  title_.setText(what == What::Stop ? TRANS("Add stop") : what == What::Rank ? TRANS("Add rank") : what == What::Other ? TRANS("Choose stop") : TRANS("Add panel"),
                 juce::dontSendNotification);
  title_.setFont(juce::FontOptions(18.0f));
  title_.setBorderSize({0, 0, 0, 0});
  addAndMakeVisible(title_);
  back_.setButtonText(TRANS("Back"));
  back_.onClick = std::move(back);
  addAndMakeVisible(back_);
  add_.setButtonText(what == What::Other ? TRANS("Choose") : TRANS("Add"));
  add_.onClick = [this] { add(); };
  addAndMakeVisible(add_);

  search_.setTextToShowWhenEmpty(TRANS("Search"), findColour(juce::Label::textColourId).withAlpha(0.5f));
  search_.setFont(juce::FontOptions(15.0f));
  search_.setText(str(wanted().words), false);
  search_.setTitle(TRANS("Search"));
  search_.onTextChange = [this] {
    wanted().words = search_.getText().toStdString();
    fillRows();
  };
  search_.onReturnKey = [this] { add(); };
  addAndMakeVisible(search_);

  shelf_.setTitle(TRANS("Organ"));
  shelf_.onChange = [this] {
    if (filling_) return;
    wanted().shelf = shelf_.getSelectedId() - 2;
    const auto& all = editor_.shelves();
    memory_.shelf = wanted().shelf >= 0 && static_cast<size_t>(wanted().shelf) < all.size() ? all[static_cast<size_t>(wanted().shelf)].name : std::string();
    fillRows();
  };
  addAndMakeVisible(shelf_);
  const juce::String families[] = {TRANS("Principals"), TRANS("Flutes"), TRANS("Strings"), TRANS("Reeds"), TRANS("Mixtures"), TRANS("Others")};
  family_.setTitle(TRANS("Family"));
  family_.addItem(TRANS("All families"), 1);
  for (int i = 0; i < 6; ++i) {
    family_.addItem(families[i], i + 2);
    if (memory_.stops.family == kFamilies[i]) family_.setSelectedId(i + 2, juce::dontSendNotification);
  }
  if (family_.getSelectedId() == 0) family_.setSelectedId(1, juce::dontSendNotification);
  family_.onChange = [this] {
    memory_.stops.family = family_.getSelectedId() > 1 ? kFamilies[family_.getSelectedId() - 2] : "";
    fillRows();
  };
  feet_.setTitle(TRANS("Footage"));
  feet_.onChange = [this] {
    if (filling_) return;
    const auto text = feet_.getText();
    memory_.stops.footage = feet_.getSelectedId() > 1 ? text.upToLastOccurrenceOf("'", false, false).toStdString() : "";
    fillRows();
  };
  if (what != What::Panel) {
    addAndMakeVisible(family_);
    addAndMakeVisible(feet_);
  }

  list_.setModel(this);
  list_.setRowHeight(38);
  list_.setMultipleSelectionEnabled(what == What::Stop || what == What::Rank || (what == What::Other && editor_.markedStops().size() > 1));
  list_.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
  list_.setTitle(title_.getText());
  addAndMakeVisible(list_);
  note_.setJustificationType(juce::Justification::centredTop);
  note_.setFont(juce::FontOptions(14.0f));
  note_.setAlpha(0.7f);
  note_.setInterceptsMouseClicks(false, false);
  addChildComponent(note_);

  if (asksDivision()) {
    divisionName_.setText(TRANS("Division"), juce::dontSendNotification);
    divisionName_.setFont(juce::FontOptions(14.0f));
    divisionName_.setAlpha(0.75f);
    divisionName_.setBorderSize({0, 0, 0, 0});
    addAndMakeVisible(divisionName_);
    division_.setTitle(TRANS("Division"));
    if (const auto* s = editor_.session()) {
      const auto here = editor_.divisionHere();
      for (const auto& k : s->keyed()) {
        const auto d = s->look()->divisions.find(k.division);
        if (d == s->look()->divisions.end()) continue;
        divisions_.push_back(k.division);
        division_.addItem(d->second.name.empty() ? juce::String(k.division) : str(d->second.name), static_cast<int>(divisions_.size()));
        if (k.division == here || (k.division == memory_.division && division_.getSelectedId() == 0)) division_.setSelectedId(static_cast<int>(divisions_.size()), juce::dontSendNotification);
      }
      if (division_.getSelectedId() == 0 && !divisions_.empty()) division_.setSelectedId(1, juce::dontSendNotification);
    }
    addAndMakeVisible(division_);
  }
  refresh();
}

Chooser::~Chooser() { list_.setModel(nullptr); }

void Chooser::refresh() {
  // What is chosen stays so: the shelves keep their places.
  std::set<Pick> chosen;
  const auto had = list_.getSelectedRows();
  for (int i = 0; i < had.size(); ++i)
    if (had[i] < rows()) chosen.insert(rows_[static_cast<size_t>(had[i])].pick);
  const auto place = list_.getVerticalPosition();
  const bool moved = place > 0.0 || !chosen.empty();
  fillShelves();
  fillRows();
  if (!moved) return;
  list_.setVerticalPosition(place);
  for (int i = 0; i < rows(); ++i)
    if (chosen.count(rows_[static_cast<size_t>(i)].pick) != 0) list_.selectRow(i, true, false);
}

void Chooser::fillShelves() {
  const juce::ScopedValueSetter<bool> set(filling_, true);
  shelf_.clear(juce::dontSendNotification);
  shelf_.addItem(TRANS("All organs"), 1);
  if (what_ == What::Panel) {
    // The kinds of organ the ready panels are of.
    std::string last;
    int kind = 0;
    for (const auto& p : editor_.readyPanels())
      if (p.organ != last) shelf_.addItem(str(last = p.organ), 2 + kind++);
    shelf_.setSelectedId(std::min(wanted().shelf, kind - 1) + 2, juce::dontSendNotification);
    return;
  }
  const auto& all = editor_.shelves();
  auto kind = Shelf::Kind::Own;
  int chosen = -1;
  for (size_t i = 0; i < all.size(); ++i) {
    if (all[i].kind != std::exchange(kind, all[i].kind)) shelf_.addSectionHeading(all[i].kind == Shelf::Kind::Ready ? TRANS("Synthetic") : TRANS("Installed"));
    shelf_.addItem(all[i].kind == Shelf::Kind::Own ? TRANS("This organ") : str(all[i].name), static_cast<int>(i) + 2);
    if (!memory_.shelf.empty() && all[i].name == memory_.shelf) chosen = static_cast<int>(i);
  }
  wanted().shelf = chosen;
  shelf_.setSelectedId(chosen + 2, juce::dontSendNotification);

  feet_.clear(juce::dontSendNotification);
  feet_.addItem(TRANS("All footages"), 1);
  feet_.setSelectedId(1, juce::dontSendNotification);
  const auto feet = footagesIn(all);
  for (size_t i = 0; i < feet.size(); ++i) {
    feet_.addItem(str(feet[i]) + "'", static_cast<int>(i) + 2);
    if (feet[i] == memory_.stops.footage) feet_.setSelectedId(static_cast<int>(i) + 2, juce::dontSendNotification);
  }
  if (feet_.getSelectedId() == 1) memory_.stops.footage.clear();
}

void Chooser::fillRows() {
  rows_.clear();
  juce::String why;
  if (what_ == What::Panel) {
    if (search_.isEmpty()) rows_.push_back({TRANS("Empty panel"), TRANS("A page for new stops"), {0, -1}});
    const auto& panels = editor_.readyPanels();
    const auto words = juce::StringArray::fromTokens(str(composite::plainLetters(wanted().words)), false);
    std::string last;
    int kind = -1;
    for (size_t i = 0; i < panels.size(); ++i) {
      const auto& p = panels[i];
      if (p.organ != last) last = p.organ, ++kind;
      if (wanted().shelf >= 0 && kind != wanted().shelf) continue;
      std::string letters = p.organ + " " + p.name;
      for (const auto& s : p.stops) letters += " " + s.name;
      const auto in = str(composite::plainLetters(letters));
      if (std::any_of(words.begin(), words.end(), [&](const juce::String& w) { return !in.contains(w); })) continue;
      rows_.push_back({str(p.name), joined(str(p.organ), TRANS("%1 stops").replace("%1", juce::String(static_cast<int>(p.stops.size())))), {0, static_cast<int>(i)}});
    }
  } else {
    const auto& shelves = editor_.shelves();
    for (const auto& p : matching(shelves, wanted())) {
      const auto& shelf = shelves[static_cast<size_t>(p.shelf)];
      const auto& stop = shelf.stops[static_cast<size_t>(p.stop)];
      rows_.push_back({str(stop.name).replaceCharacters("\r\n", "  "), joined(str(stop.division), shelf.kind == Shelf::Kind::Own ? TRANS("This organ") : str(shelf.name)), p});
    }
    if (const int at = wanted().shelf; at >= 0 && static_cast<size_t>(at) < shelves.size()) {
      const auto& shelf = shelves[static_cast<size_t>(at)];
      if (shelf.reading) why = TRANS("Reading the organ...");
      else if (!shelf.why.empty()) why = Catalogue::whyNot(shelf);
    }
  }
  note_.setText(why.isNotEmpty() ? why : TRANS("Nothing found."), juce::dontSendNotification);
  note_.setVisible(rows_.empty());
  list_.updateContent();
  list_.deselectAllRows();
  list_.setVerticalPosition(0.0);
  list_.repaint();
  add_.setEnabled(false);
  // With one left there is nothing to choose.
  if (rows_.size() == 1) list_.selectRow(0);
}

void Chooser::paint(juce::Graphics& g) {
  g.setColour(findColour(juce::Label::textColourId).withAlpha(0.15f));
  g.drawRect(list_.getBounds().expanded(1));
}

void Chooser::resized() {
  auto r = getLocalBounds().reduced(12, 0).withTrimmedTop(8);
  auto top = r.removeFromTop(26);
  back_.setBounds(top.removeFromRight(mp::ui::roomFor(back_, 60, 26) + 8));
  title_.setBounds(top);
  r.removeFromTop(8);
  search_.setBounds(r.removeFromTop(28));
  r.removeFromTop(6);
  shelf_.setBounds(r.removeFromTop(26));
  if (what_ != What::Panel) {
    r.removeFromTop(6);
    auto row = r.removeFromTop(26);
    family_.setBounds(row.removeFromLeft((row.getWidth() - 6) / 2));
    feet_.setBounds(row.withTrimmedLeft(6));
  }
  r.removeFromBottom(12);
  add_.setBounds(r.removeFromBottom(30));
  r.removeFromBottom(8);
  if (asksDivision()) {
    auto row = r.removeFromBottom(26);
    divisionName_.setBounds(row.removeFromLeft(std::min(row.getWidth() / 2, mp::ui::roomFor(divisionName_, 50) + 8)));
    division_.setBounds(row);
    r.removeFromBottom(8);
  }
  r.removeFromTop(8);
  list_.setBounds(r.reduced(1));
  note_.setBounds(list_.getBounds().reduced(8, 24));
}

bool Chooser::keyPressed(const juce::KeyPress& key) {
  if (key.isKeyCode(juce::KeyPress::escapeKey)) return back_.triggerClick(), true;
  return false;
}

void Chooser::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) {
  if (row < 0 || row >= static_cast<int>(rows_.size())) return;
  const auto text = findColour(juce::Label::textColourId);
  if (selected) {
    g.setColour(juce::Colour(0xff39a7ff).withAlpha(0.35f));
    g.fillRect(0, 0, width, height);
  }
  const auto& r = rows_[static_cast<size_t>(row)];
  g.setColour(text);
  g.setFont(juce::FontOptions(15.0f));
  g.drawText(r.name, 8, 3, width - 16, 18, juce::Justification::centredLeft);
  g.setColour(text.withAlpha(0.6f));
  g.setFont(juce::FontOptions(12.0f));
  g.drawText(r.detail, 8, 20, width - 16, 15, juce::Justification::centredLeft);
  g.setColour(text.withAlpha(0.08f));
  g.fillRect(0, height - 1, width, 1);
}

juce::String Chooser::rowText(int row) const {
  return row >= 0 && row < rows() ? rows_[static_cast<size_t>(row)].name + ", " + rows_[static_cast<size_t>(row)].detail : juce::String();
}

juce::String Chooser::getNameForRow(int row) { return rowText(row); }

void Chooser::selectedRowsChanged(int) { add_.setEnabled(list_.getNumSelectedRows() > 0); }

void Chooser::search(const juce::String& words) {
  search_.setText(words, false);
  search_.onTextChange();
}

void Chooser::pick(const std::vector<int>& rows) {
  list_.deselectAllRows();
  for (const int r : rows) list_.selectRow(r, true, false);
}

void Chooser::add() {
  const auto chosen = list_.getSelectedRows();
  if (chosen.isEmpty()) return;
  std::vector<Pick> picks;
  for (int i = 0; i < chosen.size(); ++i)
    if (chosen[i] < rows()) picks.push_back(rows_[static_cast<size_t>(chosen[i])].pick);
  const int at = division_.getSelectedId() - 1;
  const Id division = at >= 0 && static_cast<size_t>(at) < divisions_.size() ? divisions_[static_cast<size_t>(at)] : 0;
  if (division != 0) memory_.division = division;
  // The editor takes this list down.
  switch (what_) {
    case What::Stop: editor_.addStops(picks, division); break;
    case What::Rank: editor_.addRanks(picks); break;
    case What::Other: editor_.chooseStops(picks); break;
    case What::Panel: editor_.addPanel(picks.front().stop, division); break;
  }
}

}  // namespace mp::editor
