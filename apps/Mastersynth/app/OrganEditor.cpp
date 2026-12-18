#include "OrganEditor.h"

#include <algorithm>
#include <array>
#include <map>
#include <cmath>
#include <memory>
#include <vector>

#include "MastersynthHooks.h"
#include "StopTypes.h"
#include "mp_audio/DataFolder.h"
#include "mp_audio/MasterpieceProcessor.h"
#include "mp_ui/Ui.h"

namespace mastersynth {
namespace {

// ---- the source file, line by line --------------------------------------------
// Edits change only the lines they touch: comments, order and every other
// key stay as the file had them.

struct Section {
  juce::String name;
  juce::StringArray lines;

  int find(const juce::String& key) const {
    for (int i = 0; i < lines.size(); ++i)
      if (lines[i].startsWith(key + "=")) return i;
    return -1;
  }
  juce::String get(const juce::String& key) const {
    const int i = find(key);
    return i < 0 ? juce::String() : lines[i].substring(key.length() + 1);
  }
  void set(const juce::String& key, const juce::String& value) {
    if (const int i = find(key); i >= 0) {
      lines.set(i, key + "=" + value);
      return;
    }
    int at = lines.size();
    while (at > 0 && lines[at - 1].trim().isEmpty()) --at;
    lines.insert(at, key + "=" + value);
  }
  void erase(const juce::String& key) {
    if (const int i = find(key); i >= 0) lines.remove(i);
  }
};

struct Doc {
  juce::StringArray head;
  std::vector<Section> sections;

  bool read(const juce::File& file) {
    head.clear();
    sections.clear();
    if (!file.existsAsFile()) return false;
    juce::StringArray all;
    all.addLines(file.loadFileAsString());
    // The file's last newline ends its last line; it starts no empty one,
    // which text() would write back as one more blank line on every save.
    while (!all.isEmpty() && all[all.size() - 1].isEmpty()) all.remove(all.size() - 1);
    for (const auto& l : all) {
      const auto t = l.trim();
      if (t.startsWith("[") && t.endsWith("]")) {
        sections.push_back({t.substring(1, t.length() - 1), {}});
        continue;
      }
      if (sections.empty()) head.add(l);
      else sections.back().lines.add(l);
    }
    return !sections.empty();
  }
  juce::String text() const {
    juce::StringArray out(head);
    for (const auto& s : sections) {
      out.add("[" + s.name + "]");
      out.addArray(s.lines);
    }
    return out.joinIntoString("\n") + "\n";
  }
  int index(const juce::String& name) const {
    for (size_t i = 0; i < sections.size(); ++i)
      if (sections[i].name == name) return static_cast<int>(i);
    return -1;
  }
};

juce::String num3(int n) { return juce::String(n).paddedLeft('0', 3); }

// The organ as the editor shows it: divisions, their stops, each stop's ranks
// (indices into Doc::sections).
struct Stop {
  juce::String name;
  std::vector<int> ranks;
};
struct Division {
  juce::String name;
  int firstKey = 36;
  std::vector<Stop> stops;
};

std::vector<Division> divisionsOf(const Doc& doc) {
  std::vector<Division> out;
  for (int m = 0; m < 16; ++m) {
    const int mi = doc.index("Manual" + num3(m));
    if (mi < 0) continue;
    const auto& man = doc.sections[static_cast<size_t>(mi)];
    Division d;
    d.name = man.get("Name");
    d.firstKey = man.get("FirstAccessibleKeyMIDINoteNumber").getIntValue();
    if (d.firstKey <= 0) d.firstKey = 36;
    const int stops = man.get("NumberOfStops").getIntValue();
    for (int i = 1; i <= stops; ++i) {
      const int si = doc.index("Stop" + num3(man.get("Stop" + num3(i)).getIntValue()));
      if (si < 0) continue;
      const auto& st = doc.sections[static_cast<size_t>(si)];
      Stop s;
      s.name = st.get("Name");
      for (int r = 1; r <= st.get("NumberOfRanks").getIntValue(); ++r) {
        const int ri = doc.index("Rank" + num3(st.get("Rank" + num3(r)).getIntValue()));
        if (ri >= 0 && doc.sections[static_cast<size_t>(ri)].find("StopType") >= 0) s.ranks.push_back(ri);
      }
      if (!s.ranks.empty()) d.stops.push_back(std::move(s));
    }
    out.push_back(std::move(d));
  }
  return out;
}

// The rank keys, as the web editor wrote them and the app reads them.
struct Knob {
  const char* key;
  const char* label;
  double lo, hi, step, def;
  const char* unit;
  bool reload;  // in the expanded definition: the organ loads again
};
const Knob kKnobs[] = {
    {"LevelDb", "Level", -24, 12, 0.5, 0, " dB", true},
    {"TiltDb", "Brightness", -6, 6, 0.1, 0, " dB/oct", false},
    {"EvenDb", "Even harmonics", -18, 12, 0.5, 0, " dB", false},
    {"Harmonics", "Harmonics", 0, 32, 1, 0, "", false},
    {"Attack", "Speech time", 0.25, 4, 0.05, 1, "x", false},
    {"ChiffDb", "Chiff", -24, 24, 0.5, 0, " dB", false},
    {"WindDb", "Wind noise", -24, 24, 0.5, 0, " dB", false},
    {"CelesteCents", "Detune", -20, 20, 0.5, 0, " cents", false},
    {"Release", "Release time", 0.25, 4, 0.05, 1, "x", false},
};
constexpr int kKnobCount = static_cast<int>(sizeof(kKnobs) / sizeof(kKnobs[0]));

const char* const kFootages[] = {"32", "16", "10-2/3", "8", "5-1/3", "4", "2-2/3", "2", "1-3/5", "1-1/3", "1", "2/3", "1/2"};

juce::String fmt(double v) {
  if (std::abs(v - std::round(v)) < 1e-9) return juce::String(static_cast<long long>(std::llround(v)));
  return juce::String(std::round(v * 1000.0) / 1000.0);
}

// The footage a rank sounds at on `key`: its Footage, changed by its Breaks.
double feetAt(const Section& rank, int key) {
  double f = organ::parseFeet(rank.get("Footage").toStdString());
  if (!(f > 0)) f = 8.0;
  juce::StringArray items;
  items.addTokens(rank.get("Breaks"), ",", "");
  std::vector<std::pair<int, double>> breaks;
  for (const auto& it : items)
    if (it.containsChar(':')) breaks.push_back({it.getIntValue(), organ::parseFeet(it.fromFirstOccurrenceOf(":", false, false).toStdString())});
  std::sort(breaks.begin(), breaks.end());
  for (const auto& [from, feet] : breaks)
    if (key >= from && feet > 0) f = feet;
  return f;
}

organ::Voicing ownOf(const Section& rank) {
  organ::Voicing v;
  const auto num = [&](const char* k, double d) { return rank.find(k) >= 0 ? rank.get(k).getDoubleValue() : d; };
  v.tiltDb = static_cast<float>(num("TiltDb", 0));
  v.evenDb = static_cast<float>(num("EvenDb", 0));
  v.harmonics = std::max(0, static_cast<int>(num("Harmonics", 0)));
  v.attack = static_cast<float>(num("Attack", 1));
  v.chiffDb = static_cast<float>(num("ChiffDb", 0));
  v.windDb = static_cast<float>(num("WindDb", 0));
  v.celesteCents = static_cast<float>(num("CelesteCents", 0));
  v.release = static_cast<float>(num("Release", 1));
  if (!(v.attack > 0)) v.attack = 1;
  if (!(v.release > 0)) v.release = 1;
  return v;
}

juce::String noteName(int key) {
  static const char* n[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return juce::String(n[key % 12]) + juce::String(key / 12 - 1);
}

const juce::Colour kInk(0xffe8e2d4), kDim(0xff9a958a), kAccent(0xffc9a46c), kPanel(0xff1c1d21), kBack(0xff141518);

// ---- the harmonic spectrum ------------------------------------------------------

class Spectrum final : public juce::Component {
public:
  void show(const std::vector<float>& db, const juce::String& title, const juce::String& note) {
    db_ = db;
    title_ = title;
    note_ = note;
    repaint();
  }
  void paint(juce::Graphics& g) override {
    auto r = getLocalBounds().toFloat();
    g.setColour(kPanel);
    g.fillRoundedRectangle(r, 6.0f);
    r = r.reduced(12.0f);
    g.setColour(kInk);
    g.setFont(juce::FontOptions(15.0f));
    g.drawText(title_, r.removeFromTop(22.0f), juce::Justification::centredLeft);
    auto foot = r.removeFromBottom(20.0f);
    g.setColour(kDim);
    g.setFont(juce::FontOptions(13.0f));
    g.drawText(note_, foot, juce::Justification::centredLeft);
    auto axis = r.removeFromLeft(44.0f);
    const auto plot = r.withTrimmedBottom(18.0f);
    g.setFont(juce::FontOptions(12.0f));
    for (int d = 0; d >= -60; d -= 20) {
      const float y = plot.getY() + plot.getHeight() * static_cast<float>(-d) / 60.0f;
      g.setColour(juce::Colour(0xff2c2e34));
      g.drawHorizontalLine(static_cast<int>(y), plot.getX(), plot.getRight());
      g.setColour(kDim);
      g.drawText(juce::String(d) + " dB", axis.withY(y - 8.0f).withHeight(16.0f), juce::Justification::centredLeft);
    }
    if (db_.empty()) return;
    const float top = *std::max_element(db_.begin(), db_.end());
    const int slots = 32;
    const float w = plot.getWidth() / static_cast<float>(slots);
    for (int i = 0; i < static_cast<int>(db_.size()) && i < slots; ++i) {
      const float v = std::clamp(db_[static_cast<size_t>(i)] - top, -60.0f, 0.0f);
      const float h = plot.getHeight() * (60.0f + v) / 60.0f;
      g.setColour(kAccent);
      g.fillRect(juce::Rectangle<float>(plot.getX() + w * static_cast<float>(i) + 2.0f, plot.getBottom() - h, w - 4.0f, h));
    }
    g.setColour(kDim);
    for (int k : {1, 2, 4, 8, 16, 32})
      g.drawText(juce::String(k), juce::Rectangle<float>(plot.getX() + w * static_cast<float>(k - 1), plot.getBottom() + 2.0f, w, 14.0f),
                 juce::Justification::centred);
  }

private:
  std::vector<float> db_;
  juce::String title_, note_;
};

// ---- the window's content ----------------------------------------------------------

class Content final : public juce::Component, private juce::ListBoxModel, private juce::Timer {
public:
  Content(juce::Component& mainEditor, mp::MasterpieceProcessor& proc) : main_(mainEditor), proc_(proc) {
    types_.load(detail::sourcesDir());
    title_.setFont(juce::FontOptions(20.0f, juce::Font::bold));
    title_.setColour(juce::Label::textColourId, kInk);
    addAndMakeVisible(title_);
    styleLabel_.setText(TRANS("Style"), juce::dontSendNotification);
    addAndMakeVisible(styleLabel_);
    styleBox_.setTitle(TRANS("Style"));
    styleBox_.onChange = [this] { styleChanged(); };
    addAndMakeVisible(styleBox_);
    saveAs_.setButtonText(TRANS("Save as a new organ..."));
    saveAs_.onClick = [this] { askNewName(); };
    addAndMakeVisible(saveAs_);
    status_.setColour(juce::Label::textColourId, kDim);
    status_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(status_);

    list_.setTitle(TRANS("Stops"));
    list_.setModel(this);
    list_.setRowHeight(26);
    list_.setColour(juce::ListBox::backgroundColourId, kPanel);
    addAndMakeVisible(list_);

    stopName_.setFont(juce::FontOptions(18.0f));
    stopName_.setColour(juce::Label::textColourId, kInk);
    addAndMakeVisible(stopName_);
    for (auto* l : {&typeLabel_, &footLabel_, &breaksLabel_}) addAndMakeVisible(l);
    typeLabel_.setText(TRANS("Type"), juce::dontSendNotification);
    footLabel_.setText(TRANS("Footage"), juce::dontSendNotification);
    breaksLabel_.setText(TRANS("Breaks"), juce::dontSendNotification);
    int id = 1;
    for (const auto& t : types_.typeNames()) typeBox_.addItem(juce::String::fromUTF8(t.c_str()), id++);
    typeBox_.setTitle(TRANS("Type"));
    footBox_.setTitle(TRANS("Footage"));
    breaks_.setTitle(TRANS("Breaks"));
    typeBox_.onChange = [this] { setRankText("StopType", typeBox_.getText(), true); };
    addAndMakeVisible(typeBox_);
    footBox_.onChange = [this] { setRankText("Footage", footBox_.getText(), true); };
    addAndMakeVisible(footBox_);
    breaks_.setTextToShowWhenEmpty(TRANS("none, or key:footage pairs such as 49:2-2/3,61:4"), kDim);
    breaks_.onReturnKey = breaks_.onFocusLost = [this] { setRankText("Breaks", breaks_.getText().removeCharacters(" "), true); };
    addAndMakeVisible(breaks_);

    for (int i = 0; i < kKnobCount; ++i) {
      const auto& k = kKnobs[i];
      auto& row = rows_[static_cast<size_t>(i)];
      row.label.setText(TRANS(k.label), juce::dontSendNotification);
      addAndMakeVisible(row.label);
      row.slider.setSliderStyle(juce::Slider::LinearHorizontal);
      row.slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 86, 20);
      row.slider.setRange(k.lo, k.hi, k.step);
      if (k.def == 1.0) row.slider.setSkewFactorFromMidPoint(1.0);
      row.slider.setDoubleClickReturnValue(true, k.def);
      const juce::String unit = k.unit;
      const bool count = juce::String(k.key) == "Harmonics";
      row.slider.textFromValueFunction = [unit, count](double v) {
        if (count) return v > 0 ? juce::String(static_cast<int>(v)) : TRANS("all");
        return juce::String(v, unit == "x" ? 2 : 1) + unit;
      };
      row.slider.valueFromTextFunction = [](const juce::String& t) { return t.retainCharacters("-0123456789.").getDoubleValue(); };
      row.slider.setTitle(TRANS(k.label));
      row.slider.updateText();
      row.slider.onValueChange = [this, i] { knobMoved(i); };
      addAndMakeVisible(row.slider);
    }
    probeLabel_.setText(TRANS("Key"), juce::dontSendNotification);
    addAndMakeVisible(probeLabel_);
    probe_.setRange(24, 108, 1);
    probe_.setValue(60, juce::dontSendNotification);
    probe_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 20);
    probe_.textFromValueFunction = [](double v) { return noteName(static_cast<int>(v)); };
    probe_.setTitle(TRANS("Key"));
    probe_.updateText();
    probe_.onValueChange = [this] { drawSpectrum(); };
    addAndMakeVisible(probe_);
    addAndMakeVisible(spectrum_);
    hint_.setText(TRANS("Every change is saved to the organ's file and heard on the next note. Level, type, footage, "
                        "breaks and style load the organ again. Double-click a slider to set it back."),
                  juce::dontSendNotification);
    hint_.setColour(juce::Label::textColourId, kDim);
    hint_.setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(hint_);
    for (auto* b : {&rankTabs_}) addAndMakeVisible(b);

    follow();
    setSize(1120, 720);
  }

  void paint(juce::Graphics& g) override { g.fillAll(kBack); }

  void resized() override {
    auto r = getLocalBounds().reduced(14);
    auto top = r.removeFromTop(34);
    title_.setBounds(top.removeFromLeft(360));
    styleLabel_.setBounds(top.removeFromLeft(48));
    styleBox_.setBounds(top.removeFromLeft(200).reduced(0, 3));
    top.removeFromLeft(12);
    saveAs_.setBounds(top.removeFromLeft(190).reduced(0, 2));
    status_.setBounds(top);
    r.removeFromTop(10);
    list_.setBounds(r.removeFromLeft(270));
    r.removeFromLeft(16);
    stopName_.setBounds(r.removeFromTop(30));
    rankTabs_.setBounds(r.removeFromTop(32));
    layoutTabs();
    r.removeFromTop(6);
    auto labels = r.removeFromTop(20);
    auto fields = r.removeFromTop(30);
    typeLabel_.setBounds(labels.removeFromLeft(230));
    typeBox_.setBounds(fields.removeFromLeft(220));
    labels.removeFromLeft(0);
    fields.removeFromLeft(10);
    footLabel_.setBounds(labels.removeFromLeft(110));
    footBox_.setBounds(fields.removeFromLeft(100));
    fields.removeFromLeft(10);
    breaksLabel_.setBounds(labels);
    breaks_.setBounds(fields);
    r.removeFromTop(10);
    auto knobs = r.removeFromTop(5 * 30);
    auto left = knobs.removeFromLeft(knobs.getWidth() / 2 - 8);
    knobs.removeFromLeft(16);
    for (int i = 0; i < kKnobCount; ++i) {
      auto& row = rows_[static_cast<size_t>(i)];
      auto& col = i < 5 ? left : knobs;
      auto line = col.removeFromTop(30);
      row.label.setBounds(line.removeFromLeft(120));
      row.slider.setBounds(line);
    }
    r.removeFromTop(8);
    hint_.setBounds(r.removeFromBottom(36));
    auto probeRow = r.removeFromTop(28);
    probeLabel_.setBounds(probeRow.removeFromLeft(40));
    probe_.setBounds(probeRow.removeFromLeft(360));
    r.removeFromTop(6);
    spectrum_.setBounds(r);
  }

  // Follow the organ that is loaded: another organ opened shows its stops.
  void follow() {
    const auto loaded = proc_.loadedOrganFile();
    if (loaded == loaded_ && !doc_.sections.empty()) return;
    loaded_ = loaded;
    const auto stem = loaded.getFileNameWithoutExtension();
    source_ = detail::sourcesDir().getChildFile(stem + ".synth.organ");
    const bool ok = doc_.read(source_);
    divisions_ = ok ? divisionsOf(doc_) : std::vector<Division>{};
    rowsOfList_.clear();
    for (int d = 0; d < static_cast<int>(divisions_.size()); ++d) {
      rowsOfList_.push_back({d, -1});
      for (int s = 0; s < static_cast<int>(divisions_[static_cast<size_t>(d)].stops.size()); ++s) rowsOfList_.push_back({d, s});
    }
    const int organ = doc_.index("Organ");
    const juce::String name = organ >= 0 ? doc_.sections[static_cast<size_t>(organ)].get("ChurchName").replace(" (synthetic)", "") : juce::String();
    title_.setText(ok ? name : TRANS("This organ has no Mastersynth source"), juce::dontSendNotification);
    styleBox_.clear(juce::dontSendNotification);
    int id = 1;
    styleKeys_.clear();
    for (const auto& s : types_.styleNames()) {
      styleKeys_.add(juce::String::fromUTF8(s.c_str()));
      // "north-german" reads "North German".
      auto words = juce::StringArray::fromTokens(styleKeys_.strings.getLast(), "-", "");
      for (auto& w : words) w = w.substring(0, 1).toUpperCase() + w.substring(1);
      styleBox_.addItem(words.joinIntoString(" "), id++);
    }
    const auto style = organ >= 0 ? doc_.sections[static_cast<size_t>(organ)].get("SynthStyle") : juce::String();
    const int at = styleKeys_.indexOf(style);
    if (at >= 0) styleBox_.setSelectedItemIndex(at, juce::dontSendNotification);
    styleBox_.setEnabled(ok);
    saveAs_.setEnabled(ok);
    list_.updateContent();
    list_.repaint();
    // Keep the stop that was chosen when the same organ comes back from a reload.
    if (!ok) {
      select(-1, -1);
    } else if (sel_.div >= 0 && sel_.div < static_cast<int>(divisions_.size()) &&
               sel_.stop < static_cast<int>(divisions_[static_cast<size_t>(sel_.div)].stops.size())) {
      select(sel_.div, sel_.stop);
    } else {
      select(divisions_.size() > 1 ? 1 : 0, 0);
    }
  }

  juce::String stateForTest() const {
    return source_.getFileName() + " " + juce::String(static_cast<int>(divisions_.size())) + " divisions, " +
           juce::String(static_cast<int>(rowsOfList_.size())) + " rows";
  }

private:
  struct Row {
    juce::Label label;
    juce::Slider slider;
  };
  struct ListRow {
    int div, stop;
  };
  struct Sel {
    int div = -1, stop = -1, rank = 0;
  };

  // ---- the list of stops ----
  int getNumRows() override { return static_cast<int>(rowsOfList_.size()); }
  void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override {
    if (row < 0 || row >= getNumRows()) return;
    const auto [d, s] = rowsOfList_[static_cast<size_t>(row)];
    const auto& div = divisions_[static_cast<size_t>(d)];
    if (s < 0) {
      g.setColour(kAccent);
      g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
      g.drawText(div.name, 10, 0, w - 20, h, juce::Justification::bottomLeft);
      return;
    }
    if (selected) {
      g.setColour(juce::Colour(0xff2f3138));
      g.fillRoundedRectangle(4.0f, 1.0f, static_cast<float>(w - 8), static_cast<float>(h - 2), 4.0f);
    }
    const auto& stop = div.stops[static_cast<size_t>(s)];
    g.setColour(kInk);
    g.setFont(juce::FontOptions(14.0f));
    g.drawText(stop.name, 22, 0, w - 90, h, juce::Justification::centredLeft);
    if (stop.ranks.size() > 1) {
      g.setColour(kDim);
      g.setFont(juce::FontOptions(12.0f));
      g.drawText(juce::String(static_cast<int>(stop.ranks.size())) + " " + TRANS("ranks"), w - 70, 0, 60, h,
                 juce::Justification::centredRight);
    }
  }
  juce::String getNameForRow(int row) override {
    if (row < 0 || row >= getNumRows()) return {};
    const auto [d, s] = rowsOfList_[static_cast<size_t>(row)];
    const auto& div = divisions_[static_cast<size_t>(d)];
    return s < 0 ? div.name : div.stops[static_cast<size_t>(s)].name + ", " + div.name;
  }
  void selectedRowsChanged(int row) override {
    if (row < 0 || row >= getNumRows()) return;
    const auto [d, s] = rowsOfList_[static_cast<size_t>(row)];
    if (s < 0) {
      // A division's heading: its first stop.
      if (!divisions_[static_cast<size_t>(d)].stops.empty()) select(d, 0);
      return;
    }
    if (d != sel_.div || s != sel_.stop) {
      sel_.rank = 0;
      select(d, s);
    }
  }

  void select(int d, int s) {
    sel_.div = d;
    sel_.stop = s;
    const bool any = d >= 0 && s >= 0 && d < static_cast<int>(divisions_.size()) &&
                     s < static_cast<int>(divisions_[static_cast<size_t>(d)].stops.size());
    for (int i = 0; i < getNumRows(); ++i)
      if (rowsOfList_[static_cast<size_t>(i)].div == d && rowsOfList_[static_cast<size_t>(i)].stop == s) {
        list_.selectRow(i, false, true);
        break;
      }
    for (juce::Component* c : std::initializer_list<juce::Component*>{&typeBox_, &footBox_, &breaks_, &probe_})
      c->setEnabled(any);
    for (auto& row : rows_) row.slider.setEnabled(any);
    tabs_.clear();
    rankTabs_.removeAllChildren();
    if (!any) {
      stopName_.setText({}, juce::dontSendNotification);
      spectrum_.show({}, {}, {});
      return;
    }
    const auto& stop = divisions_[static_cast<size_t>(d)].stops[static_cast<size_t>(s)];
    if (sel_.rank >= static_cast<int>(stop.ranks.size())) sel_.rank = 0;
    stopName_.setText(stop.name + "   " + divisions_[static_cast<size_t>(d)].name, juce::dontSendNotification);
    for (int i = 0; i < static_cast<int>(stop.ranks.size()); ++i) {
      auto b = std::make_unique<juce::TextButton>(doc_.sections[static_cast<size_t>(stop.ranks[static_cast<size_t>(i)])].get("Footage").replace("-", " ") + "'");
      b->setClickingTogglesState(true);
      b->setRadioGroupId(4711);
      b->setColour(juce::TextButton::buttonOnColourId, kAccent);
      b->setColour(juce::TextButton::textColourOnId, kBack);
      b->setToggleState(i == sel_.rank, juce::dontSendNotification);
      b->onClick = [this, i] { sel_.rank = i; showRank(); };
      rankTabs_.addAndMakeVisible(*b);
      tabs_.push_back(std::move(b));
    }
    layoutTabs();
    showRank();
  }

  void layoutTabs() {
    int x = 0;
    for (auto& b : tabs_) {
      b->setBounds(x, 2, 70, 28);
      x += 76;
    }
  }

  Section* rank() {
    if (sel_.div < 0 || sel_.stop < 0) return nullptr;
    const auto& stop = divisions_[static_cast<size_t>(sel_.div)].stops[static_cast<size_t>(sel_.stop)];
    if (sel_.rank >= static_cast<int>(stop.ranks.size())) return nullptr;
    return &doc_.sections[static_cast<size_t>(stop.ranks[static_cast<size_t>(sel_.rank)])];
  }

  void showRank() {
    auto* r = rank();
    if (r == nullptr) return;
    const juce::ScopedValueSetter<bool> quiet(showing_, true);
    const auto type = r->get("StopType");
    typeBox_.setText(type, juce::dontSendNotification);
    footBox_.clear(juce::dontSendNotification);
    int id = 1;
    bool found = false;
    const auto foot = r->get("Footage");
    for (const char* f : kFootages) {
      footBox_.addItem(juce::String(f).replace("-", " ") + "'", id);
      footIds_[id] = f;
      if (foot == f) {
        footBox_.setSelectedId(id, juce::dontSendNotification);
        found = true;
      }
      ++id;
    }
    if (!found) {
      footBox_.addItem(foot.replace("-", " ") + "'", id);
      footIds_[id] = foot;
      footBox_.setSelectedId(id, juce::dontSendNotification);
    }
    breaks_.setText(r->get("Breaks"), juce::dontSendNotification);
    for (int i = 0; i < kKnobCount; ++i) {
      const auto& k = kKnobs[i];
      const double v = r->find(k.key) >= 0 ? r->get(k.key).getDoubleValue() : k.def;
      rows_[static_cast<size_t>(i)].slider.setValue(v, juce::dontSendNotification);
    }
    drawSpectrum();
  }

  void drawSpectrum() {
    auto* r = rank();
    if (r == nullptr) return;
    const int key = static_cast<int>(probe_.getValue());
    const double feet = feetAt(*r, key);
    const int organ = doc_.index("Organ");
    const auto style = organ >= 0 ? doc_.sections[static_cast<size_t>(organ)].get("SynthStyle").toStdString() : std::string();
    const auto own = ownOf(*r);
    ms::PipeParams p;
    float level = 0;
    if (!types_.pipe(r->get("StopType").toStdString(), feet, key, p, level, style, &own)) {
      spectrum_.show({}, TRANS("Harmonics at %1").replace("%1", noteName(key)), TRANS("Unknown stop type"));
      return;
    }
    std::vector<float> db(p.hDb.begin(), p.hDb.begin() + std::max(0, std::min(p.harmonics, ms::kMaxHarmonics)));
    // Harmonics above the limit of hearing at 48 kHz do not sound.
    while (db.size() > 1 && static_cast<double>(db.size()) * p.f0 > 0.45 * 48000.0) db.pop_back();
    const juce::String note = juce::String(feet, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".") + "' " +
                              TRANS("pipe") + ", " + juce::String(p.f0, 1) + " Hz, " + juce::String(static_cast<int>(db.size())) + " " +
                              TRANS("harmonics") + ", " + TRANS("speech") + " " + juce::String(juce::roundToInt(p.tau1 * 1000.0f)) +
                              " ms, " + TRANS("chiff") + " " + juce::String(juce::roundToInt(p.chiffDb)) + " dB, " + TRANS("wind") + " " +
                              juce::String(juce::roundToInt(p.windDb)) + " dB, " + TRANS("release") + " " +
                              juce::String(juce::roundToInt(p.releaseSeconds * 1000.0f)) + " ms";
    spectrum_.show(db, TRANS("Harmonics at %1").replace("%1", noteName(key)), note);
  }

  // ---- changes ----
  void knobMoved(int i) {
    if (showing_) return;
    auto* r = rank();
    if (r == nullptr) return;
    const auto& k = kKnobs[i];
    const double v = rows_[static_cast<size_t>(i)].slider.getValue();
    if (std::abs(v - k.def) < 1e-9) r->erase(k.key);
    else r->set(k.key, fmt(v));
    changed(k.reload);
    drawSpectrum();
  }

  void setRankText(const char* key, const juce::String& value, bool reload) {
    if (showing_) return;
    auto* r = rank();
    if (r == nullptr) return;
    juce::String v = value;
    if (juce::String(key) == "Footage") {
      const auto it = footIds_.find(footBox_.getSelectedId());
      if (it == footIds_.end()) return;
      v = it->second;
    }
    if (r->get(key) == v) return;
    if (v.isEmpty() && juce::String(key) == "Breaks") r->erase(key);
    else if (v.isEmpty()) return;
    else r->set(key, v);
    if (juce::String(key) == "Footage") {
      // The rank's tab names its footage.
      if (sel_.rank < static_cast<int>(tabs_.size())) tabs_[static_cast<size_t>(sel_.rank)]->setButtonText(v.replace("-", " ") + "'");
    }
    changed(reload);
    drawSpectrum();
  }

  void styleChanged() {
    const int organ = doc_.index("Organ");
    if (organ < 0 || showing_) return;
    const int at = styleBox_.getSelectedItemIndex();
    if (at < 0 || at >= styleKeys_.size()) return;
    doc_.sections[static_cast<size_t>(organ)].set("SynthStyle", styleKeys_[at]);
    changed(true);
    drawSpectrum();
  }

  void changed(bool reload) {
    reload_ = reload_ || reload;
    status_.setText(TRANS("Saving..."), juce::dontSendNotification);
    startTimer(350);
  }

  void timerCallback() override {
    if (isTimerRunning() && getTimerInterval() == 1000) {
      follow();
      return;
    }
    stopTimer();
    commit();
    startTimer(1000);
  }

  void commit() {
    if (source_ == juce::File() || doc_.sections.empty()) return;
    if (!source_.replaceWithText(doc_.text(), false, false, "\n")) {
      status_.setText(TRANS("Could not save %1").replace("%1", source_.getFileName()), juce::dontSendNotification);
      reload_ = false;
      return;
    }
    if (reload_) {
      reload_ = false;
      status_.setText(TRANS("Saved, loading the organ again"), juce::dontSendNotification);
      // The playable copy written again from the source, then loaded.
      const auto organ = gateOrgan(source_);
      keepSettings(organ);
      if (auto* ed = dynamic_cast<mp::ui::MasterpieceEditor*>(&main_); ed != nullptr && organ != juce::File()) ed->loadOrgan(organ);
    } else {
      detail::revoice(proc_);
      status_.setText(TRANS("Saved"), juce::dontSendNotification);
    }
  }

  // An organ's settings are filed under an ID drawn from its definition, so
  // an edited or copied organ gets a new one. The settings in use go with it:
  // with none on file, the organ would open silent in Organ settings.
  void keepSettings(const juce::File& organ) {
    if (organ == juce::File()) return;
    const auto from = proc_.settingsFileFor(proc_.loadedOrganFile());
    const auto to = mp::dataFolder().getChildFile("organs").getChildFile(
        juce::String(mp::MasterpieceProcessor::organKeyFor(organ)) + ".mporgan");
    if (from.existsAsFile() && !to.existsAsFile()) from.copyFileTo(to);
  }

  void askNewName() {
    commitPending();
    ask_ = std::make_unique<juce::AlertWindow>(TRANS("Save as a new organ"), TRANS("A name for the new organ:"),
                                               juce::MessageBoxIconType::NoIcon);
    ask_->addTextEditor("name", title_.getText() + " 2");
    if (auto* field = ask_->getTextEditor("name")) field->setTitle(TRANS("Name"));
    ask_->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    ask_->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<Content> self(this);
    ask_->enterModalState(true, juce::ModalCallbackFunction::create([self](int result) {
                            if (self == nullptr || self->ask_ == nullptr) return;
                            const auto name = self->ask_->getTextEditorContents("name").trim();
                            self->ask_->setVisible(false);
                            if (result == 1 && name.isNotEmpty()) self->saveAs(name);
                          }),
                          false);
  }

  void commitPending() {
    if (isTimerRunning() && getTimerInterval() != 1000) {
      stopTimer();
      commit();
      startTimer(1000);
    }
  }

  void saveAs(const juce::String& name) {
    const auto stem = juce::File::createLegalFileName(name).replaceCharacter(' ', '-');
    const auto file = detail::sourcesDir().getChildFile(stem + ".synth.organ");
    if (file.exists()) {
      status_.setText(TRANS("%1 exists already").replace("%1", file.getFileName()), juce::dontSendNotification);
      return;
    }
    Doc copy = doc_;
    if (const int organ = copy.index("Organ"); organ >= 0) copy.sections[static_cast<size_t>(organ)].set("ChurchName", name + " (synthetic)");
    if (!file.replaceWithText(copy.text(), false, false, "\n")) {
      status_.setText(TRANS("Could not save %1").replace("%1", file.getFileName()), juce::dontSendNotification);
      return;
    }
    const auto organ = gateOrgan(file);
    keepSettings(organ);
    if (auto* ed = dynamic_cast<mp::ui::MasterpieceEditor*>(&main_); ed != nullptr && organ != juce::File()) {
      status_.setText(TRANS("Saved as %1").replace("%1", file.getFileName()), juce::dontSendNotification);
      ed->loadOrgan(organ);
    }
  }

  juce::Component& main_;
  mp::MasterpieceProcessor& proc_;
  organ::StopTypes types_;
  Doc doc_;
  juce::File loaded_, source_;
  std::vector<Division> divisions_;
  std::vector<ListRow> rowsOfList_;
  Sel sel_;
  bool reload_ = false, showing_ = false;
  std::map<int, juce::String> footIds_;

  juce::Label title_, styleLabel_, status_, stopName_, typeLabel_, footLabel_, breaksLabel_, probeLabel_, hint_;
  juce::ComboBox styleBox_, typeBox_, footBox_;
  juce::StringArray styleKeys_;  // the styles' keys, in the box's order
  juce::TextButton saveAs_;
  juce::ListBox list_;
  juce::Component rankTabs_;
  std::vector<std::unique_ptr<juce::TextButton>> tabs_;
  juce::TextEditor breaks_;
  std::array<Row, kKnobCount> rows_;
  juce::Slider probe_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  Spectrum spectrum_;
  std::unique_ptr<juce::AlertWindow> ask_;

 public:
  void startFollowing() { startTimer(1000); }
};

class Window final : public juce::DocumentWindow {
public:
  Window(juce::Component& mainEditor, mp::MasterpieceProcessor& proc)
      : juce::DocumentWindow(TRANS("Organ editor"), kBack, juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton) {
    setUsingNativeTitleBar(true);
    auto* c = new Content(mainEditor, proc);
    c->startFollowing();
    setContentOwned(c, true);
    setResizable(true, true);
    setResizeLimits(900, 600, 4000, 3000);
    centreWithSize(getWidth(), getHeight());
  }
  void closeButtonPressed() override { setVisible(false); }
};

std::unique_ptr<Window> window;

}  // namespace

void openOrganEditor(juce::Component& mainEditor, mp::MasterpieceProcessor& proc) {
  if (!window) window = std::make_unique<Window>(mainEditor, proc);
  if (auto* c = dynamic_cast<Content*>(window->getContentComponent())) c->follow();
  window->setVisible(true);
  window->toFront(true);
}

void closeOrganEditor() { window.reset(); }

}  // namespace mastersynth
