#include "SynthView.h"

#include "OrganEar.h"

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_ui/TextRoom.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace mp::synth {
namespace {

const char* const kFootages[] = {"32", "16", "10-2/3", "8", "5-1/3", "4", "2-2/3", "2", "1-3/5", "1-1/3", "1", "2/3", "1/2"};

juce::String text(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }
juce::String keyName(int key) {
  static const char* n[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return juce::String(n[key % 12]) + juce::String(key / 12 - 1);
}
// "north-german" reads "North German".
juce::String styleName(const std::string& key) {
  auto words = juce::StringArray::fromTokens(text(key), "-", "");
  for (auto& w : words) w = w.substring(0, 1).toUpperCase() + w.substring(1);
  return words.joinIntoString(" ");
}

// The sliders of the sound editor.
struct Knob {
  juce::String label, tip;
  double lo, hi, step, neutral;
  juce::String unit;
  float Voicing::*field;  // null for the number of harmonics
};
constexpr int kKnobCount = 9;
std::array<Knob, kKnobCount> makeKnobs() {
  return {{
      {TRANS("Level"), {}, -24, 24, 0.5, 0, " dB", &Voicing::levelDb},
      {TRANS("Brightness"), TRANS("Tilts the harmonics, by this much an octave."), -6, 6, 0.1, 0, " dB", &Voicing::tiltDb},
      {TRANS("Even harmonics"), TRANS("The 2nd, 4th, 6th and so on. With less of them a pipe sounds hollow, as a stopped one does."), -18, 18,
       0.5, 0, " dB", &Voicing::evenDb},
      {TRANS("Harmonics"), TRANS("At most this many."), 1, kMaxHarmonics, 1, kMaxHarmonics, {}, nullptr},
      {TRANS("Detune"), TRANS("Beside the organ's pitch, for a celeste."), -20, 20, 0.5, 0, " cents", &Voicing::celesteCents},
      {TRANS("Speech time"), TRANS("How long the pipes take to speak."), 0.25, 4, 0.05, 1, "x", &Voicing::attack},
      {TRANS("Chiff"), TRANS("The puff of air at the start of a note."), -24, 24, 0.5, 0, " dB", &Voicing::chiffDb},
      {TRANS("Wind noise"), TRANS("The air heard while a pipe sounds."), -24, 24, 0.5, 0, " dB", &Voicing::windDb},
      {TRANS("Release time"), TRANS("How long the pipes take to stop."), 0.25, 4, 0.05, 1, "x", &Voicing::release},
  }};
}

// The kinds of pipes, under the names StopTypes has for them.
std::array<std::pair<const char*, juce::String>, 5> pipeClasses() {
  return {{{"principal", TRANS("Principals")},
           {"flute", TRANS("Flutes")},
           {"string", TRANS("Strings")},
           {"mixture", TRANS("Mixtures")},
           {"reed", TRANS("Reeds")}}};
}

void place(juce::Label& l, const juce::String& t) {
  l.setText(t, juce::dontSendNotification);
  l.setMinimumHorizontalScale(0.7f);
}

void slider(juce::Slider& s, double lo, double hi, double step, double neutral, const juce::String& unit, const juce::String& name) {
  s.setSliderStyle(juce::Slider::LinearHorizontal);
  s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 76, 20);
  s.setRange(lo, hi, step);
  if (neutral == 1.0) s.setSkewFactorFromMidPoint(1.0);
  s.setDoubleClickReturnValue(true, neutral);
  s.textFromValueFunction = [unit, step](double v) { return juce::String(v, step < 0.1 ? 2 : step < 1.0 ? 1 : 0) + unit; };
  s.valueFromTextFunction = [](const juce::String& t) { return t.retainCharacters("-0123456789.").getDoubleValue(); };
  s.setTitle(name);
  s.updateText();
}

// The harmonics of one pipe, loudest at the top.
class Spectrum final : public juce::Component {
public:
  void show(const PipeParams& p, const juce::String& note) {
    db_.clear();
    for (int k = 0; k < std::min(p.harmonics, kShown); ++k) db_.push_back(p.hDb[static_cast<size_t>(k)]);
    note_ = note;
    repaint();
  }
  void clear() {
    db_.clear();
    note_ = {};
    repaint();
  }
  void paint(juce::Graphics& g) override {
    const auto ink = findColour(juce::Label::textColourId);
    auto r = getLocalBounds().toFloat();
    g.setColour(findColour(juce::ListBox::backgroundColourId));
    g.fillRoundedRectangle(r, 4.0f);
    r = r.reduced(10.0f, 8.0f);
    g.setFont(juce::FontOptions(13.0f));
    g.setColour(ink.withMultipliedAlpha(0.75f));
    g.drawText(note_, r.removeFromTop(18.0f), juce::Justification::centredLeft);
    r.removeFromTop(8.0f);
    auto axis = r.removeFromLeft(46.0f);
    const auto plot = r.withTrimmedBottom(16.0f);
    g.setFont(juce::FontOptions(11.0f));
    for (int d = 0; d >= -60; d -= 20) {
      const float y = plot.getY() + plot.getHeight() * static_cast<float>(-d) / 60.0f;
      g.setColour(ink.withMultipliedAlpha(0.15f));
      g.fillRect(plot.getX(), y, plot.getWidth(), 1.0f);
      g.setColour(ink.withMultipliedAlpha(0.6f));
      g.drawText(juce::String(d) + " dB", axis.withY(y - 7.0f).withHeight(14.0f), juce::Justification::centredLeft);
    }
    const float w = plot.getWidth() / static_cast<float>(kShown);
    g.setColour(ink.withMultipliedAlpha(0.6f));
    for (const int k : {1, 2, 4, 8, 16, 32})
      g.drawText(juce::String(k), juce::Rectangle<float>(plot.getX() + w * static_cast<float>(k - 1) - 6.0f, plot.getBottom() + 2.0f, w + 12.0f, 14.0f),
                 juce::Justification::centred);
    if (db_.empty()) return;
    const float top = *std::max_element(db_.begin(), db_.end());
    g.setColour(findColour(juce::Slider::thumbColourId));
    for (size_t i = 0; i < db_.size(); ++i) {
      const float h = plot.getHeight() * (60.0f + std::clamp(db_[i] - top, -60.0f, 0.0f)) / 60.0f;
      g.fillRect(plot.getX() + w * static_cast<float>(i) + 1.5f, plot.getBottom() - h, std::max(1.0f, w - 3.0f), h);
    }
  }

private:
  static constexpr int kShown = 32;
  std::vector<float> db_;
  juce::String note_;
};

// A list whose rows the content draws.
class List final : public juce::ListBox, private juce::ListBoxModel {
public:
  List(const juce::String& name, int rowHeight) {
    setTitle(name);
    setRowHeight(rowHeight);
    setModel(this);
  }
  ~List() override { setModel(nullptr); }
  std::function<int()> rows;
  std::function<void(int, juce::Graphics&, juce::Rectangle<int>, bool)> draw;
  std::function<juce::String(int)> name;
  std::function<void(int)> chosen;
  std::function<void(int, const juce::MouseEvent&)> clicked;
  std::function<void()> remove;

private:
  int getNumRows() override { return rows ? rows() : 0; }
  void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override {
    if (row < 0 || row >= getNumRows()) return;
    if (selected) {
      g.setColour(findColour(juce::TextEditor::highlightColourId));
      g.fillRoundedRectangle(2.0f, 1.0f, static_cast<float>(w - 4), static_cast<float>(h - 2), 3.0f);
    }
    draw(row, g, {0, 0, w, h}, selected);
  }
  juce::String getNameForRow(int row) override { return name ? name(row) : juce::String(); }
  void selectedRowsChanged(int row) override {
    if (chosen) chosen(row);
  }
  void listBoxItemClicked(int row, const juce::MouseEvent& e) override {
    if (clicked) clicked(row, e);
  }
  void deleteKeyPressed(int) override {
    if (remove) remove();
  }
};

}  // namespace

// ------------------------------------------------------------- the content

class SynthView::Content final : public juce::Component {
public:
  Content(SynthExtension& own, MasterpieceProcessor& proc, std::function<void()> reopen)
      : own_(own), proc_(proc), reopen_(std::move(reopen)) {
    panelList_.rows = [this] { return static_cast<int>(set_.panels.size()); };
    panelList_.name = [this](int row) { return panelLine(row); };
    panelList_.draw = [this](int row, juce::Graphics& g, juce::Rectangle<int> r, bool) {
      const PanelSpec& p = set_.panels[static_cast<size_t>(row)];
      const auto ink = findColour(juce::Label::textColourId);
      r = r.reduced(10, 3);
      g.setColour(ink);
      g.setFont(juce::FontOptions(15.0f));
      g.drawText(text(p.name), r.removeFromTop(20), juce::Justification::centredLeft);
      g.setColour(ink.withMultipliedAlpha(0.65f));
      g.setFont(juce::FontOptions(12.5f));
      g.drawText(panelNote(p), r, juce::Justification::centredLeft);
    };
    panelList_.chosen = [this](int row) {
      if (filling_) return;
      panel_ = row;
      stop_ = 0;
      rank_ = 0;
      fill();
    };
    panelList_.remove = [this] { deletePanel(); };
    addAndMakeVisible(panelList_);
    button(addPanel_, TRANS("Add panel"), [this] { askPanel(); });
    button(deletePanel_, TRANS("Delete"), [this] { deletePanel(); });

    label(nameLabel_, TRANS("Name"));
    entry(name_, TRANS("Name"), [this](const juce::String& t) {
      if (auto* p = panel(); p != nullptr && t.isNotEmpty()) p->name = t.toStdString();
    });
    label(keyboardLabel_, TRANS("Keyboard"));
    keyboard_.setTitle(TRANS("Keyboard"));
    keyboard_.onChange = [this] {
      auto* p = panel();
      const int i = keyboard_.getSelectedItemIndex();
      if (p == nullptr || filling_ || i < 0 || i >= static_cast<int>(keyboards_.size())) return;
      p->division = keyboards_[static_cast<size_t>(i)].division;
      p->divisionName = keyboards_[static_cast<size_t>(i)].name;
      p->organDb = heardLevel(listenTo(proc_.organModel(), proc_.sampleLibrary(), p->division), p->organDb);
      changed();
      panelList_.repaint();
    };
    addAndMakeVisible(keyboard_);
    label(styleLabel_, TRANS("Style"));
    style_.setTitle(TRANS("Style"));
    style_.setTooltip(TRANS("How the pipes are voiced: by country and period."));
    style_.addItem(TRANS("None"), 1);
    styles_ = StopTypes::get().styleNames();
    for (size_t i = 0; i < styles_.size(); ++i) style_.addItem(styleName(styles_[i]), static_cast<int>(i) + 2);
    style_.onChange = [this] {
      auto* p = panel();
      const int id = style_.getSelectedId();
      if (p == nullptr || filling_ || id <= 0) return;
      p->style = id == 1 ? std::string() : styles_[static_cast<size_t>(id - 2)];
      changed();
      drawSpectrum();
    };
    addAndMakeVisible(style_);
    label(levelLabel_, TRANS("Level"));
    slider(level_, -24, 24, 0.5, 0, " dB", TRANS("Level"));
    level_.onValueChange = [this] {
      if (auto* p = panel(); p != nullptr && !filling_) {
        p->levelDb = static_cast<float>(level_.getValue());
        changed();
      }
    };
    addAndMakeVisible(level_);
    label(reverbLabel_, TRANS("Reverb"));
    slider(reverb_, 0, 100, 1, 0, "%", TRANS("Reverb"));
    reverb_.setTooltip(TRANS("How much of the sound comes from the church. A new panel takes it from the organ's own pipes."));
    reverb_.onValueChange = [this] {
      if (auto* p = panel(); p != nullptr && !filling_) {
        p->reverb = static_cast<float>(reverb_.getValue() / 100.0);
        changed();
      }
    };
    addAndMakeVisible(reverb_);
    label(timeLabel_, TRANS("Reverb time"));
    slider(time_, 0.5, 12, 0.1, 3, " s", TRANS("Reverb time"));
    time_.setTooltip(TRANS("How long the church rings, for every panel of this organ."));
    time_.onValueChange = [this] {
      if (filling_) return;
      set_.reverbSeconds = static_cast<float>(time_.getValue());
      changed();
    };
    addAndMakeVisible(time_);
    label(widthLabel_, TRANS("Width"));
    slider(width_, 0, 100, 1, 50, "%", TRANS("Width"));
    width_.setTooltip(TRANS("The stereo width of the pipes, for every panel of this organ. 0% is mono."));
    width_.onValueChange = [this] {
      if (filling_) return;
      set_.width = static_cast<float>(width_.getValue() / 100.0);
      changed();
    };
    addAndMakeVisible(width_);

    stopList_.rows = [this] { return panel() != nullptr ? static_cast<int>(panel()->stops.size()) : 0; };
    stopList_.name = [this](int row) { return text(panel()->stops[static_cast<size_t>(row)].name); };
    stopList_.draw = [this](int row, juce::Graphics& g, juce::Rectangle<int> r, bool) {
      const StopSpec& s = panel()->stops[static_cast<size_t>(row)];
      const auto ink = findColour(juce::Label::textColourId);
      const bool there = loaded(s), on = there && proc_.shownSwitchEngaged(switchIdOf(s));
      auto lamp = r.removeFromLeft(kLamp).toFloat().withSizeKeepingCentre(13.0f, 13.0f);
      if (on) {
        g.setColour(findColour(juce::Slider::thumbColourId));
        g.fillEllipse(lamp);
      }
      g.setColour(ink.withMultipliedAlpha(there ? 0.75f : 0.25f));
      g.drawEllipse(lamp, 1.2f);
      g.setColour(ink.withMultipliedAlpha(there ? 1.0f : 0.6f));
      g.setFont(juce::FontOptions(15.0f));
      g.drawText(text(s.name), r.withTrimmedRight(8), juce::Justification::centredLeft);
    };
    stopList_.chosen = [this](int row) {
      if (filling_) return;
      stop_ = row;
      rank_ = 0;
      fillStop();
    };
    stopList_.clicked = [this](int row, const juce::MouseEvent& e) {
      // The lamp draws the stop.
      if (e.getEventRelativeTo(&stopList_).getMouseDownX() > kLamp + 4) return;
      const StopSpec& s = panel()->stops[static_cast<size_t>(row)];
      if (loaded(s)) proc_.setSwitchEngaged(switchIdOf(s), !proc_.shownSwitchEngaged(switchIdOf(s)));
      stopList_.repaint();
    };
    stopList_.remove = [this] { deleteStop(); };
    addAndMakeVisible(stopList_);
    button(addStop_, TRANS("Add stop"), [this] { askStop(); });
    button(copyStop_, TRANS("Duplicate"), [this] {
      auto* p = panel();
      if (const auto* s = stop(); p != nullptr && s != nullptr) {
        const StopSpec like = *s;
        set_.addStop(*p, like);
        std::rotate(p->stops.begin() + stop_ + 1, p->stops.end() - 1, p->stops.end());
        ++stop_;
        changed();
        fill();
      }
    });
    button(deleteStop_, TRANS("Delete"), [this] { deleteStop(); });
    arrow(up_, 0.75f, TRANS("Move up"), [this] { moveStop(-1); });
    arrow(down_, 0.25f, TRANS("Move down"), [this] { moveStop(1); });

    label(stopLabel_, TRANS("Stop name"));
    entry(stopName_, TRANS("Stop name"), [this](const juce::String& t) {
      if (auto* s = stop(); s != nullptr && t.isNotEmpty()) s->name = t.toStdString();
    });
    label(fromLabel_, TRANS("From key"));
    from_.setTitle(TRANS("From key"));
    from_.setTooltip(TRANS("The lowest key the stop plays."));
    from_.addItem(TRANS("Lowest key"), 1);
    for (int k = 37; k <= 84; ++k) from_.addItem(keyName(k), k);
    from_.onChange = [this] {
      auto* s = stop();
      const int id = from_.getSelectedId();
      if (s == nullptr || filling_ || id <= 0) return;
      s->from = id == 1 ? 0 : id;
      changed();
    };
    addAndMakeVisible(from_);
    button(addRank_, "+", [this] {
      auto* s = stop();
      if (s == nullptr || static_cast<int>(s->ranks.size()) >= PanelSet::kMostRanks) return;
      s->ranks.push_back(s->ranks.empty() ? RankSpec{} : s->ranks[static_cast<size_t>(rank_)]);
      rank_ = static_cast<int>(s->ranks.size()) - 1;
      changed();
      fillStop();
    });
    addRank_.setTooltip(TRANS("Add a rank"));
    addRank_.setTitle(TRANS("Add a rank"));
    button(deleteRank_, juce::String::charToString(0x2212), [this] {
      auto* s = stop();
      if (s == nullptr || s->ranks.size() < 2) return;
      s->ranks.erase(s->ranks.begin() + rank_);
      rank_ = std::min(rank_, static_cast<int>(s->ranks.size()) - 1);
      changed();
      fillStop();
    });
    deleteRank_.setTooltip(TRANS("Delete this rank"));
    deleteRank_.setTitle(TRANS("Delete this rank"));

    label(typeLabel_, TRANS("Pipes"));
    type_.setTitle(TRANS("Pipes"));
    types_ = StopTypes::get().names();
    addTypes();
    type_.onChange = [this] {
      auto* r = rank();
      const int id = type_.getSelectedId();
      if (r == nullptr || filling_ || id <= 0) return;
      r->type = types_[static_cast<size_t>(id - 1)];
      changed();
      drawSpectrum();
    };
    addAndMakeVisible(type_);
    label(feetLabel_, TRANS("Footage"));
    feet_.setTitle(TRANS("Footage"));
    for (int i = 0; i < static_cast<int>(std::size(kFootages)); ++i) feet_.addItem(juce::String(kFootages[i]) + "'", i + 1);
    feet_.onChange = [this] {
      auto* r = rank();
      if (r == nullptr || filling_ || feet_.getText().isEmpty()) return;
      r->feet = feet_.getText().removeCharacters("'").toStdString();
      changed();
      fillRankTabs();
      drawSpectrum();
    };
    addAndMakeVisible(feet_);
    label(breaksLabel_, TRANS("Breaks"));
    breaks_.setTooltip(TRANS("For a mixture: the footage from a key on, as in 48:2, 60:2-2/3. The keys are MIDI notes; 60 is middle C."));
    entry(breaks_, TRANS("Breaks"), [this](const juce::String& t) {
      if (auto* r = rank()) r->breaks = t.removeCharacters(" '").toStdString();
    });

    for (int i = 0; i < kKnobCount; ++i) {
      const Knob& k = knobs_[static_cast<size_t>(i)];
      auto& row = rows_[static_cast<size_t>(i)];
      label(row.name, k.label);
      slider(row.slider, k.lo, k.hi, k.step, k.neutral, k.unit, k.label);
      row.slider.setTooltip(k.tip);
      if (k.field == nullptr) {
        const juce::String all = TRANS("All");
        row.slider.textFromValueFunction = [all](double v) { return v >= kMaxHarmonics ? all : juce::String(static_cast<int>(v)); };
        row.slider.updateText();
      }
      row.slider.onValueChange = [this, i] {
        auto* r = rank();
        if (r == nullptr || filling_) return;
        const double v = rows_[static_cast<size_t>(i)].slider.getValue();
        if (const auto field = knobs_[static_cast<size_t>(i)].field; field != nullptr) r->voicing.*field = static_cast<float>(v);
        else r->voicing.harmonics = v >= kMaxHarmonics ? 0 : static_cast<int>(v);
        changed();
        drawSpectrum();
      };
      addAndMakeVisible(row.slider);
    }
    label(keyLabel_, TRANS("Key"));
    slider(key_, 36, 96, 1, 60, "", TRANS("Key"));
    key_.textFromValueFunction = [](double v) { return keyName(static_cast<int>(v)); };
    key_.setValue(60, juce::dontSendNotification);
    key_.updateText();
    key_.onValueChange = [this] {
      drawSpectrum();
      if (listening_) soundKey();
    };
    addAndMakeVisible(key_);
    button(listen_, TRANS("Test note"), [this] { listen(!listening_); });
    listen_.setTooltip(TRANS("Sounds this stop alone, on this key or the one you play, while you voice it."));
    addAndMakeVisible(spectrum_);

    label(note_, {});
    button(load_, TRANS("Load the changes"), [this] {
      save();
      listen(false);
      if (reopen_) reopen_();
    });
    take();
  }

  ~Content() override {
    listen(false);
    save();
  }

  // Ten times a second.
  void tick() {
    if (proc_.organLoading()) {
      if (isEnabled()) {
        listening_ = false;
        setEnabled(false);
      }
      return;
    }
    if (!isEnabled()) setEnabled(true);
    if (opening_ != own_.opening()) take();
    if (unsaved_ > 0 && --unsaved_ == 0) save();
    // Knobs moved on the console, by a piston or by MIDI.
    stopList_.repaint();
  }

  // One column of lists beside the sound editor, or one under the other where
  // there is no room.
  static constexpr int kWide = 900, kNarrowHeight = 1190;
  void resized() override {
    auto r = getLocalBounds().reduced(12);
    auto foot = r.removeFromBottom(32);
    load_.setBounds(foot.removeFromRight(170).reduced(0, 2));
    note_.setBounds(foot);
    r.removeFromBottom(8);
    if (getWidth() >= kWide) {
      layPanels(r.removeFromLeft(std::min(240, getWidth() / 4)));
      r.removeFromLeft(14);
      layStops(r.removeFromLeft(std::min(320, getWidth() * 3 / 10)));
      r.removeFromLeft(14);
      laySound(r);
    } else {
      layPanels(r.removeFromTop(210));
      r.removeFromTop(12);
      layStops(r.removeFromTop(460));
      r.removeFromTop(12);
      laySound(r);
    }
  }

  void addPreset(const PresetPanel* preset, const std::string& style) {
    if (keyboards_.empty()) return;
    // The pedal for a pedal's stops; for a manual's, the keyboard of that
    // name, or else the one of the panel chosen, or else the first.
    const PanelKeyboard* at = nullptr;
    const juce::String wanted = preset != nullptr ? text(preset->name) : juce::String();
    for (const auto& k : keyboards_)
      if (preset != nullptr && k.pedal == preset->pedal && text(k.name).containsIgnoreCase(wanted)) at = &k;
    if (at == nullptr && panel() != nullptr)
      for (const auto& k : keyboards_)
        if (k.division == panel()->division && (preset == nullptr || k.pedal == preset->pedal)) at = &k;
    for (const auto& k : keyboards_)
      if (at == nullptr && k.pedal == (preset != nullptr && preset->pedal)) at = &k;
    if (at == nullptr) at = &keyboards_.front();
    auto& p = set_.add(preset, style, at->division, at->name);
    if (p.name.empty()) p.name = TRANS("New panel").toStdString();
    // As loud as the organ's own stops there, in the same church.
    const OrganSound own = listenTo(proc_.organModel(), proc_.sampleLibrary(), p.division);
    p.organDb = heardLevel(own, 0.0f);
    p.reverb = own.reverb;
    if (set_.panels.size() == 1 && own.reverb > 0.0f) set_.reverbSeconds = std::clamp(own.reverbSeconds, 0.5f, 12.0f);
    if (set_.panels.size() == 1 && own.stereo > 0) set_.width = own.width;
    panel_ = static_cast<int>(set_.panels.size()) - 1;
    stop_ = rank_ = 0;
    changed();
    fill();
  }

  void select(int panel, int stop, int rank) {
    panel_ = panel;
    stop_ = stop;
    rank_ = rank;
    fill();
  }
  const PanelSet& set() const { return set_; }
  bool toLoad() const { return toLoad_; }

private:
  static constexpr int kLamp = 30;
  struct Row {
    juce::Label name;
    juce::Slider slider;
  };

  PanelSpec* panel() {
    return panel_ >= 0 && panel_ < static_cast<int>(set_.panels.size()) ? &set_.panels[static_cast<size_t>(panel_)] : nullptr;
  }
  StopSpec* stop() {
    auto* p = panel();
    return p != nullptr && stop_ >= 0 && stop_ < static_cast<int>(p->stops.size()) ? &p->stops[static_cast<size_t>(stop_)] : nullptr;
  }
  RankSpec* rank() {
    auto* s = stop();
    return s != nullptr && rank_ >= 0 && rank_ < static_cast<int>(s->ranks.size()) ? &s->ranks[static_cast<size_t>(rank_)] : nullptr;
  }
  static float heardLevel(const OrganSound& own, float otherwise) {
    return own.pipes < 3 ? otherwise : std::clamp(own.organDb, -40.0f, 40.0f);
  }
  // Whether the organ that is open has this stop.
  bool loaded(const StopSpec& s) const {
    return !proc_.organLoading() && proc_.organModel().stops.count(stopIdOf(s)) != 0;
  }

  // ---- making the parts ----
  void label(juce::Label& l, const juce::String& t) {
    place(l, t);
    addAndMakeVisible(l);
  }
  void button(juce::TextButton& b, const juce::String& t, std::function<void()> f) {
    b.setButtonText(t);
    b.onClick = std::move(f);
    addAndMakeVisible(b);
  }
  void arrow(juce::ArrowButton& b, float, const juce::String& t, std::function<void()> f) {
    b.setTitle(t);
    b.setTooltip(t);
    b.onClick = std::move(f);
    addAndMakeVisible(b);
  }
  void entry(juce::TextEditor& e, const juce::String& t, std::function<void(const juce::String&)> set) {
    e.setTitle(t);
    e.setSelectAllWhenFocused(true);
    e.setJustification(juce::Justification::centredLeft);
    const auto take = [this, &e, set = std::move(set)] {
      if (filling_) return;
      set(e.getText().trim());
      changed();
      panelList_.repaint();
      stopList_.repaint();
      drawSpectrum();
    };
    e.onReturnKey = e.onFocusLost = take;
    addAndMakeVisible(e);
  }
  void addTypes() {
    for (const auto& [cls, title] : pipeClasses()) {
      type_.addSectionHeading(title);
      for (size_t i = 0; i < types_.size(); ++i)
        if (StopTypes::get().classOf(types_[i]) == cls) type_.addItem(text(types_[i]), static_cast<int>(i) + 1);
    }
  }

  // ---- laying them out ----
  void layPanels(juce::Rectangle<int> r) {
    auto foot = r.removeFromBottom(28);
    r.removeFromBottom(6);
    addPanel_.setBounds(foot.removeFromLeft(foot.getWidth() * 3 / 5 - 3));
    foot.removeFromLeft(6);
    deletePanel_.setBounds(foot);
    panelList_.setBounds(r);
  }
  void layStops(juce::Rectangle<int> r) {
    const int names = ui::columnFor(
        {&nameLabel_, &keyboardLabel_, &styleLabel_, &levelLabel_, &reverbLabel_, &timeLabel_, &widthLabel_}, 84, 150);
    for (const auto& [label, c] : std::initializer_list<std::pair<juce::Label*, juce::Component*>>{
             {&nameLabel_, &name_}, {&keyboardLabel_, &keyboard_}, {&styleLabel_, &style_}, {&levelLabel_, &level_},
             {&reverbLabel_, &reverb_}, {&timeLabel_, &time_}, {&widthLabel_, &width_}}) {
      auto line = r.removeFromTop(26);
      r.removeFromTop(4);
      label->setBounds(line.removeFromLeft(names));
      c->setBounds(line);
    }
    r.removeFromTop(4);
    auto foot = r.removeFromBottom(28);
    r.removeFromBottom(6);
    down_.setBounds(foot.removeFromRight(24).withSizeKeepingCentre(16, 14));
    up_.setBounds(foot.removeFromRight(24).withSizeKeepingCentre(16, 14));
    foot.removeFromRight(4);
    const int add = ui::roomFor(addStop_, 88, 28), copy = ui::roomFor(copyStop_, 60, 28), del = ui::roomFor(deleteStop_, 60, 28);
    if (add + copy + del + 12 <= foot.getWidth()) {
      ui::layAcross(foot, 6, {{&addStop_, add}, {&copyStop_, copy}, {&deleteStop_, del}});
    } else {  // long words take two rows
      ui::layAcross(foot, 6, {{&copyStop_, copy}, {&deleteStop_, del}});
      ui::layAcross(r.removeFromBottom(28), 6, {{&addStop_, add}});
      r.removeFromBottom(6);
    }
    stopList_.setBounds(r);
  }
  void laySound(juce::Rectangle<int> r) {
    auto line = r.removeFromTop(26);
    const int names = ui::columnFor({&stopLabel_, &typeLabel_, &breaksLabel_, &keyLabel_}, 78, 130);
    const int from = ui::roomFor(fromLabel_, 72), keys = ui::roomFor(from_, 134, 26);
    stopLabel_.setBounds(line.removeFromLeft(names));
    // Long words would leave the stop's name too little: its lowest key stands under it.
    const bool below = line.getWidth() - 12 - from - keys < 180;
    auto right = line.removeFromRight(below ? 0 : from + keys);
    stopName_.setBounds(below ? line : line.withTrimmedRight(12));
    if (below) {
      r.removeFromTop(4);
      right = r.removeFromTop(26).withTrimmedLeft(names - 5);
    }
    fromLabel_.setBounds(right.removeFromLeft(from));
    from_.setBounds(right.removeFromLeft(keys));
    r.removeFromTop(8);
    line = r.removeFromTop(26);
    deleteRank_.setBounds(line.removeFromRight(28));
    line.removeFromRight(4);
    addRank_.setBounds(line.removeFromRight(28));
    line.removeFromRight(8);
    tabs_ = line;
    layTabs();
    r.removeFromTop(8);
    line = r.removeFromTop(26);
    typeLabel_.setBounds(line.removeFromLeft(names));
    const int feetName = ui::roomFor(feetLabel_, 64);
    auto feet = line.removeFromRight(feetName + 86);
    type_.setBounds(line.withTrimmedRight(12));
    feetLabel_.setBounds(feet.removeFromLeft(feetName));
    feet_.setBounds(feet);
    r.removeFromTop(4);
    line = r.removeFromTop(26);
    breaksLabel_.setBounds(line.removeFromLeft(names));
    breaks_.setBounds(line);
    r.removeFromTop(8);
    const bool two = r.getWidth() >= 560;
    auto left = r.removeFromTop((two ? 5 : 9) * 28);
    auto second = two ? left.removeFromRight(left.getWidth() / 2 - 8) : juce::Rectangle<int>();
    if (two) left.removeFromRight(8);
    int knobNames = 112;
    for (const auto& k : rows_) knobNames = std::max(knobNames, ui::roomFor(k.name, 112));
    knobNames = std::min(knobNames, 150);
    for (int i = 0; i < kKnobCount; ++i) {
      auto& column = two && i >= 5 ? second : left;
      auto knob = column.removeFromTop(28).reduced(0, 1);
      rows_[static_cast<size_t>(i)].name.setBounds(knob.removeFromLeft(knobNames));
      rows_[static_cast<size_t>(i)].slider.setBounds(knob);
    }
    r.removeFromTop(6);
    line = r.removeFromTop(26);
    keyLabel_.setBounds(line.removeFromLeft(names));
    listen_.setBounds(line.removeFromRight(ui::roomFor(listen_, 110, 26)));
    line.removeFromRight(12);
    key_.setBounds(line);
    r.removeFromTop(8);
    spectrum_.setBounds(r);
  }
  void layTabs() {
    auto r = tabs_;
    const int n = std::max(1, static_cast<int>(rankTabs_.size()));
    const int w = std::min(78, (r.getWidth() - 4 * (n - 1)) / n);
    for (auto& b : rankTabs_) {
      b->setBounds(r.removeFromLeft(w));
      r.removeFromLeft(4);
    }
  }

  // ---- the panels of the organ that is open ----
  void take() {
    opening_ = own_.opening();
    set_ = own_.panels();
    unsaved_ = 0;
    listening_ = false;
    keyboards_ = panelKeyboards(proc_.organModel());
    keyboard_.clear(juce::dontSendNotification);
    int id = 1;
    for (const auto& k : keyboards_)
      keyboard_.addItem(k.name.empty() ? TRANS("Division %1").replace("%1", juce::String(static_cast<int>(k.division))) : text(k.name), id++);
    toLoad_ = own_.needsOpening(set_);
    fill();
  }

  juce::String panelNote(const PanelSpec& p) const {
    const juce::String stops = TRANS("%1 stops").replace("%1", juce::String(static_cast<int>(p.stops.size())));
    for (const auto& k : keyboards_)
      if (k.division == p.division || k.name == p.divisionName) return text(k.name) + ", " + stops;
    return TRANS("This organ has no keyboard for it");
  }
  juce::String panelLine(int row) const {
    if (row < 0 || row >= static_cast<int>(set_.panels.size())) return {};
    const PanelSpec& p = set_.panels[static_cast<size_t>(row)];
    return text(p.name) + ", " + panelNote(p);
  }

  void fill() {
    const juce::ScopedValueSetter<bool> guard(filling_, true);
    panel_ = std::clamp(panel_, 0, std::max(0, static_cast<int>(set_.panels.size()) - 1));
    panelList_.updateContent();
    panelList_.selectRow(panel_);
    panelList_.repaint();
    auto* p = panel();
    for (juce::Component* c : std::initializer_list<juce::Component*>{&deletePanel_, &name_, &keyboard_, &style_, &level_, &width_, &reverb_,
                                                                      &time_, &stopList_, &addStop_})
      c->setEnabled(p != nullptr);
    addPanel_.setEnabled(!keyboards_.empty());
    name_.setText(p != nullptr ? text(p->name) : juce::String(), false);
    int at = -1;
    if (p != nullptr)
      for (size_t i = 0; i < keyboards_.size(); ++i)
        if (keyboards_[i].division == p->division || (at < 0 && keyboards_[i].name == p->divisionName)) at = static_cast<int>(i);
    keyboard_.setSelectedItemIndex(at, juce::dontSendNotification);
    int style = p != nullptr ? 1 : 0;
    for (size_t i = 0; p != nullptr && i < styles_.size(); ++i)
      if (styles_[i] == p->style) style = static_cast<int>(i) + 2;
    style_.setSelectedId(style, juce::dontSendNotification);
    level_.setValue(p != nullptr ? p->levelDb : 0.0, juce::dontSendNotification);
    width_.setValue(100.0 * set_.width, juce::dontSendNotification);
    reverb_.setValue(p != nullptr ? 100.0 * p->reverb : 0.0, juce::dontSendNotification);
    time_.setValue(set_.reverbSeconds, juce::dontSendNotification);
    stopList_.updateContent();
    fillStop();
  }

  void fillStop() {
    const juce::ScopedValueSetter<bool> guard(filling_, true);
    const int stops = panel() != nullptr ? static_cast<int>(panel()->stops.size()) : 0;
    stop_ = std::clamp(stop_, 0, std::max(0, stops - 1));
    if (stops > 0) stopList_.selectRow(stop_);
    else stopList_.deselectAllRows();
    stopList_.repaint();
    auto* s = stop();
    for (juce::Component* c : std::initializer_list<juce::Component*>{&copyStop_, &deleteStop_, &up_, &down_, &stopName_, &from_, &addRank_})
      c->setEnabled(s != nullptr);
    stopName_.setText(s != nullptr ? text(s->name) : juce::String(), false);
    from_.setSelectedId(s == nullptr ? 0 : s->from >= 37 && s->from <= 84 ? s->from : 1, juce::dontSendNotification);
    fillRankTabs();
    fillRank();
    if (listening_) listen(true);
    says();
  }

  void fillRankTabs() {
    rankTabs_.clear();
    auto* s = stop();
    const int n = s != nullptr ? static_cast<int>(s->ranks.size()) : 0;
    for (int i = 0; i < n; ++i) {
      auto b = std::make_unique<juce::TextButton>(text(s->ranks[static_cast<size_t>(i)].feet) + "'");
      b->setClickingTogglesState(false);
      b->setToggleState(i == rank_, juce::dontSendNotification);
      b->setTitle(TRANS("Rank %1").replace("%1", juce::String(i + 1)));
      b->onClick = [this, i] {
        rank_ = i;
        // Not from inside the button that is about to go.
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<Content>(this)] {
          if (safe != nullptr) safe->fillStop();
        });
      };
      addAndMakeVisible(*b);
      rankTabs_.push_back(std::move(b));
    }
    deleteRank_.setEnabled(n > 1);
    layTabs();
  }

  void fillRank() {
    const juce::ScopedValueSetter<bool> guard(filling_, true);
    auto* r = rank();
    type_.setEnabled(r != nullptr);
    feet_.setEnabled(r != nullptr);
    breaks_.setEnabled(r != nullptr);
    key_.setEnabled(r != nullptr);
    listen_.setEnabled(r != nullptr);
    int id = 0;
    for (size_t i = 0; r != nullptr && i < types_.size(); ++i)
      if (types_[i] == r->type) id = static_cast<int>(i) + 1;
    type_.setSelectedId(id, juce::dontSendNotification);
    feet_.setText(r != nullptr ? text(r->feet) + "'" : juce::String(), juce::dontSendNotification);
    breaks_.setText(r != nullptr ? text(r->breaks).replace(",", ", ") : juce::String(), false);
    for (int i = 0; i < kKnobCount; ++i) {
      auto& s = rows_[static_cast<size_t>(i)].slider;
      s.setEnabled(r != nullptr);
      const Knob& k = knobs_[static_cast<size_t>(i)];
      double v = k.neutral;
      if (r != nullptr && k.field != nullptr) v = r->voicing.*(k.field);
      if (r != nullptr && k.field == nullptr && r->voicing.harmonics > 0) v = r->voicing.harmonics;
      s.setValue(v, juce::dontSendNotification);
    }
    drawSpectrum();
  }

  void drawSpectrum() {
    const auto* r = rank();
    if (r == nullptr) {
      spectrum_.clear();
      return;
    }
    const int key = static_cast<int>(key_.getValue());
    const double feet = r->feetAt(key);
    PipeParams p;
    float db = 0.0f;
    if (!StopTypes::get().pipe(r->type, feet, key, panel()->style, r->voicing, p, db)) {
      spectrum_.clear();
      return;
    }
    spectrum_.show(p, TRANS("Harmonics of %1").replace("%1", keyName(key)) + ", " + juce::String(p.f0, 1) + " Hz");
  }

  // ---- what is done to them ----
  void changed() {
    own_.hear(opening_, set_);
    unsaved_ = 5;  // half a second after the last one
    toLoad_ = own_.needsOpening(set_);
    says();
  }
  void save() {
    unsaved_ = 0;
    own_.setReverbSeconds(opening_, set_.reverbSeconds);
    if (opening_ == own_.opening() && !own_.save(opening_, set_) && !(set_.panels.empty()))
      place(note_, TRANS("The panels could not be saved."));
  }
  void says() {
    load_.setVisible(toLoad_);
    juce::String t;
    if (proc_.loadedOrganFile() == juce::File()) t = TRANS("Open an organ to add stops to it.");
    else if (keyboards_.empty()) t = TRANS("No keyboard of this organ can take a panel.");
    else if (toLoad_) t = TRANS("Load the changes to play the new stops.");
    else if (set_.panels.empty()) t = TRANS("A panel is a set of stops for one keyboard of this organ.");
    else t = TRANS("The stops are on the console, on a page for each panel.");
    place(note_, t);
  }

  void deletePanel() {
    if (panel() == nullptr) return;
    set_.panels.erase(set_.panels.begin() + panel_);
    stop_ = rank_ = 0;
    changed();
    fill();
  }
  void deleteStop() {
    auto* p = panel();
    if (stop() == nullptr) return;
    p->stops.erase(p->stops.begin() + stop_);
    rank_ = 0;
    changed();
    fill();
  }
  void moveStop(int by) {
    auto* p = panel();
    const int to = stop_ + by;
    if (stop() == nullptr || to < 0 || to >= static_cast<int>(p->stops.size())) return;
    std::swap(p->stops[static_cast<size_t>(stop_)], p->stops[static_cast<size_t>(to)]);
    stop_ = to;
    changed();
    fill();
  }

  void askPanel() {
    juce::PopupMenu menu;
    const auto& organs = presets();
    for (size_t o = 0; o < organs.size(); ++o) {
      juce::PopupMenu sub;
      for (size_t p = 0; p < organs[o].panels.size(); ++p)
        sub.addItem(static_cast<int>(1000 + o * 100 + p), text(organs[o].panels[p].name) + "  (" +
                                                              TRANS("%1 stops").replace("%1", juce::String(static_cast<int>(organs[o].panels[p].stops.size()))) + ")");
      menu.addSubMenu(o == 0 ? TRANS("For a small organ") : text(organs[o].name), sub);
      if (o == 0) menu.addSeparator();
    }
    menu.addSeparator();
    menu.addItem(1, TRANS("Empty panel"));
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(addPanel_),
                       [safe = juce::Component::SafePointer<Content>(this)](int id) {
                         if (safe == nullptr || id == 0) return;
                         if (id == 1) return safe->addPreset(nullptr, {});
                         const auto& o = presets()[static_cast<size_t>((id - 1000) / 100)];
                         safe->addPreset(&o.panels[static_cast<size_t>((id - 1000) % 100)], o.style);
                       });
  }

  void askStop() {
    juce::PopupMenu menu;
    for (const auto& [cls, title] : pipeClasses()) {
      juce::PopupMenu sub;
      for (size_t i = 0; i < types_.size(); ++i)
        if (StopTypes::get().classOf(types_[i]) == cls) sub.addItem(static_cast<int>(i) + 1, text(types_[i]));
      menu.addSubMenu(title, sub);
    }
    // Whole stops, mixtures and cornets with their breaks, from the panels the
    // program comes with.
    menu.addSeparator();
    const auto& organs = presets();
    for (size_t o = 0; o < organs.size(); ++o) {
      juce::PopupMenu sub;
      for (size_t p = 0; p < organs[o].panels.size(); ++p) {
        juce::PopupMenu stops;
        for (size_t s = 0; s < organs[o].panels[p].stops.size(); ++s)
          stops.addItem(static_cast<int>(100000 + o * 10000 + p * 100 + s), text(organs[o].panels[p].stops[s].name));
        sub.addSubMenu(text(organs[o].panels[p].name), stops);
      }
      menu.addSubMenu(o == 0 ? TRANS("For a small organ") : text(organs[o].name), sub);
    }
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(addStop_),
                       [safe = juce::Component::SafePointer<Content>(this)](int id) {
                         if (safe != nullptr && id != 0) safe->addStop(id);
                       });
  }
  void addStop(int id) {
    auto* p = panel();
    if (p == nullptr) return;
    StopSpec s;
    if (id >= 100000) {
      const int n = id - 100000;
      s = presets()[static_cast<size_t>(n / 10000)].panels[static_cast<size_t>(n / 100 % 100)].stops[static_cast<size_t>(n % 100)];
    } else {
      RankSpec r;
      r.type = types_[static_cast<size_t>(id - 1)];
      const bool pedal = std::any_of(keyboards_.begin(), keyboards_.end(), [p](const auto& k) { return k.division == p->division && k.pedal; });
      if (pedal) r.feet = "16";
      s.name = r.type + " " + r.feet;
      s.ranks.push_back(r);
    }
    set_.addStop(*p, s);
    stop_ = static_cast<int>(p->stops.size()) - 1;
    rank_ = 0;
    changed();
    fill();
    stopList_.scrollToEnsureRowIsOnscreen(stop_);
  }

  // ---- this stop alone, on a held key ----
  void listen(bool on) {
    auto* s = stop();
    if (on && (s == nullptr || !loaded(*s))) on = false;
    if (on) {
      VoicingTarget t;
      for (size_t r = 0; r < s->ranks.size(); ++r) t.ranks.push_back(rankIdOf(*s, static_cast<int>(r)));
      proc_.setVoicingTarget(t);
      proc_.setTestNote(true);
      listening_ = true;
      soundKey();
    } else if (listening_) {
      listening_ = false;
      if (!proc_.organLoading()) proc_.setTestNote(false);
    }
    listen_.setToggleState(listening_, juce::dontSendNotification);
  }
  void soundKey() {
    // As a key of the first keyboard there is: which one makes no difference
    // to a test note.
    const auto& keyboards = proc_.organModel().keyboards;
    const int key = static_cast<int>(key_.getValue());
    if (keyboards.empty() || proc_.testNoteKey() == key) return;
    proc_.pressKeyDirect(keyboards.begin()->first, key, true);
    proc_.pressKeyDirect(keyboards.begin()->first, key, false);
  }

  SynthExtension& own_;
  MasterpieceProcessor& proc_;
  std::function<void()> reopen_;

  uint32_t opening_ = 0;
  PanelSet set_;
  std::vector<PanelKeyboard> keyboards_;
  std::vector<std::string> types_, styles_;
  int panel_ = 0, stop_ = 0, rank_ = 0;
  int unsaved_ = 0;  // ticks to the next save
  bool filling_ = false, toLoad_ = false, listening_ = false;

  List panelList_{TRANS("Panels"), 44};
  juce::TextButton addPanel_, deletePanel_;
  juce::Label nameLabel_, keyboardLabel_, styleLabel_, levelLabel_, widthLabel_, reverbLabel_, timeLabel_;
  juce::TextEditor name_;
  juce::ComboBox keyboard_, style_;
  juce::Slider level_, width_, reverb_, time_;
  List stopList_{TRANS("Stops"), 26};
  juce::TextButton addStop_, copyStop_, deleteStop_;
  juce::ArrowButton up_{"up", 0.75f, juce::Colours::grey}, down_{"down", 0.25f, juce::Colours::grey};

  juce::Label stopLabel_, fromLabel_, typeLabel_, feetLabel_, breaksLabel_, keyLabel_;
  juce::TextEditor stopName_, breaks_;
  juce::ComboBox from_, type_, feet_;
  std::vector<std::unique_ptr<juce::TextButton>> rankTabs_;
  juce::Rectangle<int> tabs_;
  juce::TextButton addRank_, deleteRank_;
  const std::array<Knob, kKnobCount> knobs_ = makeKnobs();
  std::array<Row, kKnobCount> rows_;
  juce::Slider key_;
  juce::TextButton listen_;
  Spectrum spectrum_;

  juce::Label note_;
  juce::TextButton load_;
};

SynthView::SynthView(SynthExtension& own, MasterpieceProcessor& proc, std::function<void()> reopen)
    : content_(std::make_unique<Content>(own, proc, std::move(reopen))) {
  viewport_.setViewedComponent(content_.get(), false);
  viewport_.setScrollBarsShown(true, false);
  addAndMakeVisible(viewport_);
  setSize(1120, 640);
  startTimer(100);
}

SynthView::~SynthView() {
  stopTimer();
  viewport_.setViewedComponent(nullptr, false);
}

void SynthView::timerCallback() { content_->tick(); }

void SynthView::resized() {
  viewport_.setBounds(getLocalBounds());
  const bool wide = getWidth() >= Content::kWide;
  const int height = std::max(getHeight(), wide ? 520 : Content::kNarrowHeight);
  const int bar = height > getHeight() ? viewport_.getScrollBarThickness() : 0;
  content_->setSize(getWidth() - bar, height);
}

void SynthView::addPanel(const PresetPanel* preset, const std::string& style) { content_->addPreset(preset, style); }
void SynthView::select(int panel, int stop, int rank) { content_->select(panel, stop, rank); }
const PanelSet& SynthView::panels() const { return content_->set(); }
bool SynthView::changesToLoad() const { return content_->toLoad(); }

}  // namespace mp::synth
