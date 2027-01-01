#include "EditPane.h"

#include "Editor.h"
#include "Harmonics.h"

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_ui/Console.h"
#include "../mp_ui/Styles.h"

#include <algorithm>

namespace mp::editor {

namespace {

juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }

// Some of its pipes have no recordings.
bool isSynthetic(const EditSession& s, Id stop) {
  const auto& parts = s.parts(stop);
  return std::any_of(parts.begin(), parts.end(), [](const auto& p) { return !p.made.recipe.empty(); });
}

// The divisions with a name, and `also`, in the organ's own order.
std::vector<Id> divisionsOf(const OrganModel& organ, Id also = 0) {
  std::vector<Id> out;
  for (const auto& [id, d] : organ.divisions)
    if (!d.name.empty() || id == also) out.push_back(id);
  std::sort(out.begin(), out.end());
  return out;
}

}  // namespace

EditPane::EditPane(Editor& editor) : editor_(editor) {
  setWantsKeyboardFocus(true);
  name_.setFont(juce::FontOptions(17.0f, juce::Font::bold));
  name_.setMinimumHorizontalScale(0.7f);
  addAndMakeVisible(name_);
  button(undo_, TRANS("Undo"), "Ctrl+Z", [this] { editor_.undo(); });
  button(redo_, TRANS("Redo"), "Ctrl+Y", [this] { editor_.redo(); });
  button(save_, TRANS("Save"), "Ctrl+S", [this] { editor_.save(); });
  button(done_, TRANS("Done"), {}, [this] { editor_.leave({}); });
  button(add_, TRANS("Add"), {}, [this] {
    juce::PopupMenu m;
    editor_.addMenu(m);
    juce::Component::SafePointer<EditPane> self(this);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&add_), [self](int item) {
      if (self != nullptr && self->editor_.isOn()) self->editor_.added(item);
    });
  });
  button(play_, TRANS("Play organ"), TRANS("Clicks play the console instead of editing it."), [this] { editor_.setPlaying(!editor_.isPlaying()); });
  addAndMakeVisible(scroll_);
}

EditPane::~EditPane() { cancelPendingUpdate(); }

void EditPane::button(juce::TextButton& b, const juce::String& text, const juce::String& tip, std::function<void()> press) {
  b.setButtonText(text);
  b.setTooltip(tip);
  b.setWantsKeyboardFocus(false);
  b.onClick = std::move(press);
  addAndMakeVisible(b);
}

void EditPane::paint(juce::Graphics& g) {
  g.fillAll(mp::ui::windowBackground());
  g.setColour(findColour(juce::Label::textColourId).withAlpha(0.2f));
  g.fillRect(0, 0, 1, getHeight());
  g.fillRect(12, scroll_.getY() - 1, getWidth() - 24, 1);
}

void EditPane::resized() {
  auto r = getLocalBounds().withTrimmedLeft(1);
  r.removeFromTop(8);
  name_.setBounds(r.removeFromTop(26).reduced(8, 0));
  r.removeFromTop(4);
  const auto across = [](juce::Rectangle<int> row, std::vector<juce::Component*> parts) {
    const int gap = 6, w = (row.getWidth() - gap * (static_cast<int>(parts.size()) - 1)) / static_cast<int>(parts.size());
    for (auto* p : parts) {
      p->setBounds(row.removeFromLeft(w));
      row.removeFromLeft(gap);
    }
  };
  across(r.removeFromTop(28).reduced(12, 0), {&undo_, &redo_, &save_, &done_});
  r.removeFromTop(8);
  across(r.removeFromTop(28).reduced(12, 0), {&add_, &play_});
  r.removeFromTop(9);
  scroll_.setBounds(r);
  if (chooser_ != nullptr) chooser_->setBounds(r);
  form_.setSize(scroll_.getMaximumVisibleWidth(), std::max(1, form_.heightFor(scroll_.getMaximumVisibleWidth())));
  scroll_.fit();
}

bool EditPane::keyPressed(const juce::KeyPress& key) { return editor_.keyPressed(key); }

void EditPane::rebuild() { triggerAsyncUpdate(); }

void EditPane::focusName() {
  focusName_ = true;
  triggerAsyncUpdate();
}

void EditPane::refresh() {
  auto* s = editor_.session();
  if (s == nullptr) return;
  name_.setText(str(s->look()->organName) + (s->changed() ? " *" : ""), juce::dontSendNotification);
  const bool free = !editor_.isBusy();
  undo_.setEnabled(free && s->canUndo());
  redo_.setEnabled(free && s->canRedo());
  save_.setEnabled(free && s->changed());
  add_.setEnabled(free);
  play_.setColour(juce::TextButton::buttonOnColourId, mp::ui::chosenColour());
  play_.setToggleState(editor_.isPlaying(), juce::dontSendNotification);
  if (isUpdatePending()) return;
  if (shape() != shape_) triggerAsyncUpdate();
  else form_.refresh();
}

void EditPane::choose(Chooser::What what) {
  if (!editor_.isOn()) return;
  editor_.gather();
  chooser_ = std::make_unique<Chooser>(editor_, what, memory_, [this] {
    // Its own button is still being pressed.
    juce::MessageManager::callAsync([self = juce::Component::SafePointer<EditPane>(this)] {
      if (self != nullptr) self->chose();
    });
  });
  addAndMakeVisible(*chooser_);
  scroll_.setVisible(false);
  resized();
  if (isShowing()) chooser_->grabKeyboardFocus();
}

void EditPane::chose() {
  if (chooser_ == nullptr) return;
  // It may be the one that asks: it goes with the next message. The pane keeps
  // it until then, as a message left at the end of the program would outlive the
  // screen.
  chooser_->setVisible(false);
  gone_.push_back(std::move(chooser_));
  juce::MessageManager::callAsync([self = juce::Component::SafePointer<EditPane>(this)] {
    if (self != nullptr) self->gone_.clear();
  });
  scroll_.setVisible(true);
  rebuild();
}

void EditPane::showSound(bool show) {
  sounding_ = show;
  soundOf_ = -1;
  turned_ = true;
  triggerAsyncUpdate();
}

juce::String EditPane::shape() const {
  auto* s = editor_.session();
  if (s == nullptr) return {};
  juce::String out;
  const auto& marked = editor_.marked();
  out << editor_.page() << "/" << editor_.layout() << "/" << editor_.console().pageCount() << (choosing_ ? "p" : "") << (sounding_ ? "s" : "");
  for (const auto& t : marked) {
    out << " " << static_cast<int>(t.kind) << ":" << t.id;
    if (t.kind == Thing::Kind::Picture) out << (editor_.artOf(t.id) ? "a" : "");
  }
  for (const Id stop : editor_.stopsInHand()) {
    out << "/";
    for (const auto& p : s->parts(stop)) out << (p.made.recipe.empty() ? "r" : "m");
  }
  return out;
}

void EditPane::handleAsyncUpdate() {
  auto* s = editor_.session();
  const auto had = scroll_.getViewPosition();
  form_.clear();
  shape_ = {};
  if (s == nullptr) return;
  const auto& marked = editor_.marked();
  const auto things = editor_.alike(marked);
  const bool wasChoosing = choosing_;
  if (things.empty()) choosing_ = false;
  const auto stops = editor_.stopsInHand();
  sounding_ = sounding_ && std::any_of(stops.begin(), stops.end(), [&](Id stop) { return isSynthetic(*s, stop); });
  if (choosing_) pictureForm(*s, things);
  else if (sounding_) soundForm(*s, stops);
  else if (marked.empty()) pageForm(*s);
  else if (marked.size() == 1) thingForm(*s, marked[0]);
  else severalForm(*s);
  shape_ = shape();
  refresh();
  resized();
  // The same things, with a field more or less: the page stays where it is.
  const bool same = shown_ == marked && wasChoosing == choosing_ && !std::exchange(turned_, false);
  shown_ = marked;
  scroll_.setViewPosition(same ? had : juce::Point<int>());
  if (std::exchange(focusName_, false)) form_.focusFirst();
}

void EditPane::choosePicture(bool choose) {
  choosing_ = choose;
  turned_ = true;
  triggerAsyncUpdate();
}

void EditPane::showFields() {
  choosing_ = sounding_ = false;
  turned_ = true;
  triggerAsyncUpdate();
}

void EditPane::pictureRow(const std::vector<Id>& things) {
  if (things.empty()) return;
  const Id first = things.front();
  form_.picture(TRANS("Picture"),
                [this, first] {
                  const auto p = editor_.pictureOf(first);
                  return p.image != 0 ? editor_.console().picture(p.image, std::max(1, p.off)) : juce::Image();
                },
                [this] { choosePicture(); });
}

void EditPane::pictureForm(EditSession& s, const std::vector<Id>& things) {
  const Id first = things.front();
  const int count = static_cast<int>(things.size());
  form_.title([this, first, count] { return count > 1 ? TRANS("%1 selected").replace("%1", juce::String(count)) : editor_.nameOf({Thing::Kind::Picture, first}); }, TRANS("Picture"));
  form_.buttons({{TRANS("Back"), [this] { choosePicture(false); }, {}, {}}});
  if (const auto art = editor_.artOf(first); art) {
    const auto* style = Library::style(art->style);
    const auto change = [this, things](const std::function<void(Art&)>& f, const char* merge) {
      editor_.dress(things, [this, f](Id id) {
        auto a = editor_.artOf(id);
        Art to = a ? *a : editor_.artFor(Library::styles(Library::For::Switch).front(), id);
        f(to);
        return to;
      }, merge);
    };
    if (style->coloured)
      form_.colour(TRANS("Colour"), [this, first] { const auto a = editor_.artOf(first); return juce::Colour(0xff000000u | static_cast<juce::uint32>(a ? a->colour.value_or(Art::kWood) : Art::kWood)); },
                   [change](juce::Colour c) { change([&](Art& a) { a.colour = static_cast<int>(c.getARGB() & 0xffffffu); }, "ring"); });
    if (style->lettered)
      form_.text(TRANS("Letters"), [this, first] { const auto a = editor_.artOf(first); return a ? str(a->text.value_or(a->name)) : juce::String(); },
                 [change](const juce::String& t) {
                   change([&](Art& a) {
                     if (t.isEmpty() || t.toStdString() == a.name) a.text.reset();
                     else a.text = t.toStdString();
                   }, "");
                 });
  }
  const auto now = [this, first] { return editor_.pictureOf(first); };
  std::vector<Form::Thumb> own;
  for (const auto& p : s.pictures(first))
    own.push_back({{}, [this, p] { return editor_.console().picture(p.image, std::max(1, p.off)); },
                   [now, p] { const auto n = now(); return n.image == p.image && n.on == p.on && n.off == p.off; },
                   [this, things, p] { editor_.dress(things, p); }});
  if (!own.empty()) {
    form_.heading(TRANS("This organ"));
    form_.thumbs(std::move(own));
  }
  form_.heading(TRANS("Library"));
  std::vector<Form::Thumb> made;
  for (const auto& style : Library::styles(Editor::purposeOf(editor_.kindOf({Thing::Kind::Picture, first}))))
    made.push_back({style.name,
                    [this, style, first] {
                      // As it is at its own size, whatever that of the thing.
                      auto a = editor_.artFor(style, first);
                      a.width = style.width;
                      a.height = style.height;
                      return editor_.library().preview(a, false);
                    },
                    [this, style, first] { const auto a = editor_.artOf(first); return a && a->style == style.id; },
                    [this, style, things] { editor_.dress(things, [this, style](Id id) { return editor_.artFor(style, id); }); }});
  form_.thumbs(std::move(made));
}

namespace {

// "C2", "f#3", "Bb4" or a MIDI number.
std::optional<int> noteOf(const juce::String& text) {
  const auto t = text.trim().toLowerCase();
  if (t.isEmpty()) return std::nullopt;
  if (t.containsOnly("0123456789")) return t.getIntValue();
  static const int steps[] = {9, 11, 0, 2, 4, 5, 7};
  if (t[0] < 'a' || t[0] > 'g') return std::nullopt;
  int note = steps[t[0] - 'a'], at = 1;
  if (t[1] == '#' || t[1] == 0x266f) ++note, ++at;
  else if (t[1] == 'b' || t[1] == 0x266d) --note, ++at;
  const auto octave = t.substring(at).trim();
  if (octave.isEmpty() || !octave.containsOnly("-0123456789")) return std::nullopt;
  return note + 12 * (octave.getIntValue() + 1);
}

juce::String noteName(int note) { return juce::MidiMessage::getMidiNoteName(std::clamp(note, 0, 127), true, true, 4); }

}  // namespace

void EditPane::listenRow() {
  const auto tip = TRANS("Sounds the selected stops alone, on this key or the one you play.");
  form_.number({TRANS("Key"), 0, 127, [this] { return std::optional<int>(editor_.listenKey()); }, [this](int v) { editor_.setListenKey(v); }, tip, noteName, noteOf},
               {TRANS("Test note"), [this] { editor_.listen(!editor_.isListening()); }, [this] { return editor_.canListen(); }, tip, [this] { return editor_.isListening(); }});
}

Form::Button EditPane::soundButton(std::function<void()> press) { return {TRANS("Sound"), std::move(press), {}, TRANS("The kind of pipes and their voicing.")}; }

Form::Button EditPane::matchButton() {
  return {TRANS("Match"), [this] { editor_.match(); }, {}, TRANS("Gives these pipes the loudness and the reverb of the stops beside them.")};
}

void EditPane::rankRows(Id stop) {
  const auto parts = editor_.session()->parts(stop);
  form_.heading(TRANS("Ranks"));
  const Form::Button other{TRANS("Choose stop"), [this] { choose(Chooser::What::Other); }, {}, TRANS("Replaces the name and the pipes with those of another stop.")};
  if (parts.empty()) {
    form_.note(TRANS("This stop has no pipes yet."));
    form_.buttons({other});
    return;
  }
  if (!editor_.session()->isLoaded(stop)) form_.note(TRANS("Save the organ to play this stop."));
  auto* own = editor_.processor().extension();
  const auto part = [this, stop](size_t i) {
    const auto all = editor_.session()->parts(stop);
    return i < all.size() ? all[i] : EditSession::Part();
  };
  for (size_t i = 0; i < parts.size(); ++i) {
    const std::string merge = std::to_string(i);
    form_.named([part, i] { const auto p = part(i); return str(p.name) + (p.source.name.empty() ? juce::String() : " (" + str(p.source.name) + ")"); },
                parts.size() > 1 ? std::function<void()>([this, stop, i] { editor_.edit([&](EditSession& e) { e.dropPart(stop, i); }); }) : nullptr, TRANS("Delete"));
    if (own != nullptr && !parts[i].made.recipe.empty())
      form_.buttons({soundButton([this, i, count = parts.size()] {
        showSound();
        soundOf_ = count > 1 ? static_cast<int>(i) : -1;
      })});
    form_.slider(TRANS("Level"), -40.0, 20.0, 0.5, 0.0, " dB", [part, i] { return part(i).made.gain.value_or(0.0); },
                 [this, stop, i, merge](double v) {
                   editor_.edit([&](EditSession& e) { e.sound(stop, i, "Level", [&](OrganEdits::Rank& r) { r.gain = v != 0.0 ? std::optional<double>(v) : std::nullopt; }, "level" + merge); });
                 },
                 [this] { if (auto* s = editor_.session()) s->settle(); });
    // It can end sooner than it was recorded.
    if (const double church = editor_.churchOf(editor_.loadedRank(parts[i])), whole = std::round(10.0 * church) / 10.0; whole >= 0.6)
      form_.slider(TRANS("Release"), 0.3, whole, 0.1, whole, " s",
                   [part, i, church, whole] {
                     const double faster = part(i).made.releaseDecay.value_or(0.0);
                     return faster > 0.0 ? std::min(whole, 60.0 / (60.0 / church + faster)) : whole;
                   },
                   [this, stop, i, merge, church, whole](double v) {
                     editor_.edit([&](EditSession& e) {
                       e.sound(stop, i, "Release", [&](OrganEdits::Rank& r) { r.releaseDecay = v < whole - 0.05 ? std::optional<double>(60.0 / v - 60.0 / church) : std::nullopt; }, "release" + merge);
                     });
                   },
                   [this] { if (auto* s = editor_.session()) s->settle(); }, TRANS("How long the reverb lasts after the key is released."));
    const auto change = [this, stop, i](const char* what, const std::function<void(OrganEdits::StopRank&)>& f, const std::string& m) {
      editor_.edit([&](EditSession& e) { e.keys(stop, i, what, f, m); });
    };
    form_.numbers({{TRANS("Keys"), 0, 127, [part, i] { return std::optional<int>(part(i).firstKey); },
                    [part, i, change, merge](int v) {
                      const auto p = part(i);
                      const int last = std::max(v, p.firstKey + p.keys - 1);
                      change("Keys", [&](OrganEdits::StopRank& r) { r.firstKey = v, r.keys = last - v + 1; }, "keys" + merge);
                    },
                    TRANS("The lowest key that plays this rank."), noteName, noteOf},
                   {juce::String::charToString(0x2013), 0, 127, [part, i] { const auto p = part(i); return std::optional<int>(p.firstKey + p.keys - 1); },
                    [part, i, change, merge](int v) {
                      const int first = std::min(v, part(i).firstKey);
                      change("Keys", [&](OrganEdits::StopRank& r) { r.firstKey = first, r.keys = v - first + 1; }, "keys" + merge);
                    },
                    TRANS("The highest key that plays this rank."), noteName, noteOf}});
    form_.numbers({{TRANS("Shift"), -60, 60, [part, i] { return std::optional<int>(part(i).shift); },
                    [change, merge](int v) { change("Shift", [&](OrganEdits::StopRank& r) { r.shift = v != 0 ? std::optional<int>(v) : std::nullopt; }, "shift" + merge); },
                    TRANS("Semitones from the key to the pipe. 12 sounds one octave higher."), {}, {}},
                   {TRANS("Tuning"), -1200, 1200, [part, i] { return std::optional<int>(juce::roundToInt(part(i).made.tuning.value_or(0.0))); },
                    [this, stop, i, merge](int v) {
                      editor_.edit([&](EditSession& e) { e.sound(stop, i, "Tuning", [&](OrganEdits::Rank& r) { r.tuning = v != 0 ? std::optional<double>(v) : std::nullopt; }, "tuning" + merge); });
                    },
                    TRANS("In cents. 100 cents are one semitone."), {}, {}}});
  }
  form_.buttons({{TRANS("Add rank"), [this] { choose(Chooser::What::Rank); }, [this, stop] { return editor_.session()->parts(stop).size() < static_cast<size_t>(OrganEdits::kMostRanks); },
                  TRANS("Adds pipes that sound together with the others of this stop.")},
                 other});
  if (editor_.canMatch()) form_.buttons({matchButton()});
}

void EditPane::soundForm(EditSession& s, const std::vector<Id>& stops) {
  // The ranks without recordings.
  EditSession::Ranks made;
  for (const Id stop : stops) {
    const auto& parts = s.parts(stop);
    for (size_t i = 0; i < parts.size(); ++i)
      if (!parts[i].made.recipe.empty()) made.emplace_back(stop, i);
  }
  const Id only = stops.size() == 1 ? stops.front() : 0;
  const auto at = [only](int rank) { return std::pair(only, static_cast<size_t>(rank)); };
  if (soundOf_ >= 0 && std::find(made.begin(), made.end(), at(soundOf_)) == made.end()) soundOf_ = -1;
  form_.title([this, only, count = stops.size()] {
    const auto look = editor_.session()->look();
    const auto it = look->stops.find(only);
    return it != look->stops.end() ? str(it->second.name) : TRANS("%1 selected").replace("%1", juce::String(count));
  }, TRANS("Sound"));
  form_.buttons({{TRANS("Back"), [this] { showSound(false); }, {}, {}}});
  if (only != 0 && made.size() > 1)
    form_.choice(TRANS("Rank"),
                 [this, made] {
                   Form::Choices all{{1, TRANS("All")}};
                   const auto& now = editor_.session()->parts(made.front().first);
                   for (size_t i = 0; i < made.size(); ++i) all.emplace_back(static_cast<int>(i) + 2, made[i].second < now.size() ? str(now[made[i].second].name) : juce::String());
                   return all;
                 },
                 [this, made, at] { return soundOf_ < 0 ? 1 : static_cast<int>(std::find(made.begin(), made.end(), at(soundOf_)) - made.begin()) + 2; },
                 [this, made](int i) {
                   soundOf_ = i < 2 ? -1 : static_cast<int>(made[static_cast<size_t>(i - 2)].second);
                   refresh();
                 });
  const auto which = [this, made, at] { return soundOf_ >= 0 ? EditSession::Ranks{at(soundOf_)} : made; };
  const auto part = [this](const std::pair<Id, size_t>& one) -> const EditSession::Part* {
    const auto& all = editor_.session()->parts(one.first);
    return one.second < all.size() ? &all[one.second] : nullptr;
  };
  // What the first of them says, and whether the others say the same.
  const auto value = [part, which](const std::string& key, const std::string& otherwise) {
    std::pair<std::string, bool> out{otherwise, true};
    bool first = true;
    for (const auto& one : which()) {
      const auto* p = part(one);
      if (p == nullptr) continue;
      const auto* v = recipeValue(p->made.recipe, key);
      const std::string says = v != nullptr ? *v : otherwise;
      if (std::exchange(first, false)) out.first = says;
      else out.second = out.second && says == out.first;
    }
    return out;
  };
  const auto put = [this, which](const RecipeField& f, const std::string& v, bool neutral, const std::string& merge) {
    editor_.edit([&](EditSession& e) {
      e.sound(which(), f.key, [&](OrganEdits::Rank& r) {
        std::erase_if(r.recipe, [&](const auto& one) { return str(one.first).equalsIgnoreCase(str(f.key)); });
        if (!neutral) r.recipe[f.key] = v;
      }, merge);
    });
  };
  const auto settle = [this] { if (auto* e = editor_.session()) e->settle(); };
  const auto* own = editor_.processor().extension();
  listenRow();
  auto picture = std::make_unique<Harmonics>();
  picture->setName("Harmonics");
  auto* shown = picture.get();
  form_.add(std::move(picture), 136, [this, own, shown, which, part] {
    const auto ranks = which();
    const auto* p = ranks.empty() ? nullptr : part(ranks.front());
    auto tone = p != nullptr ? own->toneOf(p->made.recipe, editor_.listenKey() + p->shift) : PipeTone();
    const juce::String title = tone.hz > 0.0 ? TRANS("Harmonics of %1").replace("%1", noteName(editor_.listenKey())) + ", " + juce::String(tone.hz, 1) + " Hz" : juce::String();
    shown->show(std::move(tone), title);
  });
  form_.heading(TRANS("Pipes"));
  const auto fields = own->fields();
  for (const auto& f : fields) {
    if (f.kind == RecipeField::Kind::Choice) {
      form_.choice(f.name,
                   [f, value] {
                     Form::Choices all;
                     juce::String group;
                     const auto [now, same] = value(f.key, "");
                     bool known = now.empty();
                     for (size_t i = 0; i < f.choices.size(); ++i) {
                       if (f.choices[i].group != group) all.emplace_back(0, group = f.choices[i].group);
                       all.emplace_back(static_cast<int>(i) + 1, f.choices[i].name);
                       known = known || f.choices[i].value == now;
                     }
                     // One of the file's that the list does not have.
                     if (!known) all.insert(all.begin(), {static_cast<int>(f.choices.size()) + 1, str(now)});
                     return all;
                   },
                   [f, value] {
                     const auto [now, same] = value(f.key, "");
                     if (!same) return 0;
                     const auto it = std::find_if(f.choices.begin(), f.choices.end(), [&](const auto& c) { return c.value == now; });
                     return static_cast<int>(it - f.choices.begin()) + 1;
                   },
                   [f, put](int i) {
                     if (static_cast<size_t>(i) <= f.choices.size()) put(f, f.choices[static_cast<size_t>(i - 1)].value, f.choices[static_cast<size_t>(i - 1)].value.empty(), {});
                   },
                   f.tip);
    } else if (f.kind == RecipeField::Kind::Text) {
      form_.text(f.name, [f, value] {
                   const auto [now, same] = value(f.key, "");
                   return same ? str(now) : juce::String();
                 }, [f, put](const juce::String& t) { put(f, t.trim().toStdString(), t.trim().isEmpty(), {}); });
    } else {
      form_.slider(f.name, f.lowest, f.highest, f.step, f.neutral, f.unit,
                   [f, value] { return str(value(f.key, juce::String(f.neutral).toStdString()).first).getDoubleValue(); },
                   [f, put](double v) { put(f, juce::String(v, f.step < 1.0 ? 2 : 0).toStdString(), v == f.neutral, "recipe " + f.key); }, settle, f.tip);
    }
  }
  form_.heading(TRANS("Reverb"));
  const juce::String all = TRANS("For all synthetic stops of this organ.");
  form_.slider(TRANS("Reverb time"), 0.5, 12.0, 0.1, 3.0, " s", [this] { return editor_.session()->edits().reverbSeconds.value_or(3.0); },
               [this](double v) { editor_.edit([&](EditSession& e) { e.change("Reverb time", [&](OrganEdits& o) { o.reverbSeconds = v; }, "reverb"); }); }, settle, all);
  form_.slider(TRANS("Width"), 0.0, 100.0, 1.0, 50.0, "%", [this] { return 100.0 * editor_.session()->edits().reverbWidth.value_or(0.5); },
               [this](double v) { editor_.edit([&](EditSession& e) { e.change("Width", [&](OrganEdits& o) { o.reverbWidth = v / 100.0; }, "width"); }); }, settle, all);
}

void EditPane::pageForm(EditSession& s) {
  const Id page = editor_.page();
  const auto look = [this] { return editor_.session()->look(); };
  const auto pageOf = [look, page]() -> const DisplayPage* {
    static const DisplayPage none;
    const auto l = look();
    const auto it = l->displayPages.find(page);
    return it != l->displayPages.end() ? &it->second : &none;
  };
  form_.title([pageOf] { return str(pageOf()->name); }, TRANS("Page"));
  form_.text(TRANS("Name"), [pageOf] { return str(pageOf()->name); },
             [this, page](const juce::String& t) { editor_.edit([&](EditSession& e) { e.renamePage(page, t.toStdString()); }); });
  const auto count = [this] { return static_cast<int>(editor_.session()->pages().size()); };
  const auto placeOf = [this, page] {
    const auto all = editor_.session()->pages();
    return static_cast<int>(std::find(all.begin(), all.end(), page) - all.begin());
  };
  form_.buttons({{TRANS("Move left"), [this, page] { editor_.edit([&](EditSession& e) { e.movePage(page, -1); }); }, [placeOf] { return placeOf() > 0; }, {}},
                 {TRANS("Move right"), [this, page] { editor_.edit([&](EditSession& e) { e.movePage(page, 1); }); }, [placeOf, count] { return placeOf() + 1 < count(); }, {}},
                 {TRANS("Delete"), [this, page] { editor_.edit([&](EditSession& e) { e.removePage(page); }); }, [count] { return count() > 1; }, {}}});
  form_.heading(TRANS("Organ"));
  form_.text(TRANS("Name"), [look] { return str(look()->organName); },
             [this](const juce::String& t) { editor_.edit([&](EditSession& e) { e.renameOrgan(t.toStdString()); }); });
  const auto divisions = divisionsOf(*s.look());
  if (!divisions.empty()) form_.heading(TRANS("Divisions"));
  for (const Id id : divisions)
    form_.text({}, [look, id] { return str(look()->divisions.at(id).name); },
               [this, id](const juce::String& t) { editor_.edit([&](EditSession& e) { e.renameDivision(id, t.toStdString()); }); });
}

void EditPane::placeRows(Thing thing) {
  using N = Form::Number;
  const auto bounds = [this, thing] { return editor_.marks().boundsOf(thing); };
  const auto put = [this, thing](std::optional<int> x, std::optional<int> y, std::optional<int> w, std::optional<int> h) {
    if (thing.kind == Thing::Kind::Picture) {
      // The fields say the part that is touched, the file the whole picture.
      const auto had = editor_.marks().boundsOf(thing);
      const juce::Rectangle<int> to(x.value_or(had.getX()), y.value_or(had.getY()), w.value_or(had.getWidth()), h.value_or(had.getHeight()));
      const auto all = editor_.marks().wholeFor(thing, to), before = editor_.marks().wholeFor(thing, had);
      const auto other = [](int now, int was) { return now != was ? std::optional<int>(now) : std::nullopt; };
      x = other(all.getX(), before.getX());
      y = other(all.getY(), before.getY());
      w = w ? std::optional<int>(all.getWidth()) : std::nullopt;
      h = h ? std::optional<int>(all.getHeight()) : std::nullopt;
      // One side alone would leave the other as the picture has it.
      if (w && !h) h = all.getHeight();
      if (h && !w) w = all.getWidth();
    }
    editor_.edit([&](EditSession& e) { e.place(thing, x, y, w, h, editor_.layout(), "place"); });
  };
  // Without a box a text stands at a point, which is not its corner.
  const auto text = [this, thing]() -> const TextInstance* { return thing.kind == Thing::Kind::Text ? editor_.session()->text(thing.id) : nullptr; };
  const auto point = [this, text, bounds]() -> juce::Point<int> {
    const auto* t = text();
    if (t == nullptr) return bounds().getPosition();
    const int l = editor_.layout();
    const auto* in = t->posRelativeToInstance ? editor_.session()->picture(t->attachedInstanceId) : nullptr;
    return {t->xFor(l) + (in != nullptr ? in->leftFor(l) : 0), t->yFor(l) + (in != nullptr ? in->topFor(l) : 0)};
  };
  form_.heading(TRANS("Position"));
  form_.numbers({N{"X", -20000, 20000, [point] { return std::optional<int>(point().x); }, [put](int v) { put(v, {}, {}, {}); }, {}},
                 N{"Y", -20000, 20000, [point] { return std::optional<int>(point().y); }, [put](int v) { put({}, v, {}, {}); }, {}}});
  if (thing.kind == Thing::Kind::Keyboard) return;
  form_.numbers({N{TRANS("Width"), 1, 20000, [bounds] { return std::optional<int>(bounds().getWidth()); }, [put](int v) { put({}, {}, v, {}); }, {}},
                 N{TRANS("Height"), 1, 20000, [bounds] { return std::optional<int>(bounds().getHeight()); }, [put](int v) { put({}, {}, {}, v); }, {}}});
}

void EditPane::commonRows() {
  const auto things = [this] { return editor_.marked(); };
  if (editor_.console().pageCount() > 1)
    form_.choice(TRANS("Page"),
                 [this] {
                   Form::Choices all;
                   for (int i = 0; i < editor_.console().pageCount(); ++i) all.emplace_back(i + 1, editor_.console().pageName(i));
                   return all;
                 },
                 [this] { return editor_.console().currentPage() + 1; },
                 [this, things](int i) {
                   const Id to = editor_.console().pageId(i - 1);
                   editor_.edit([&](EditSession& e) { e.toPage(things(), to); });
                 });
  const auto pictures = [things] {
    const auto all = things();
    return std::any_of(all.begin(), all.end(), [](Thing t) { return t.kind == Thing::Kind::Picture; });
  };
  const auto notKeyboard = [things] {
    const auto all = things();
    return std::any_of(all.begin(), all.end(), [](Thing t) { return t.kind != Thing::Kind::Keyboard; });
  };
  form_.buttons({{TRANS("Duplicate"), [this] { editor_.duplicate(); }, notKeyboard, "Ctrl+D"},
                 {TRANS("Delete"), [this] { editor_.remove(); }, {}, "Del"},
                 {TRANS("To front"), [this, things] { editor_.edit([&](EditSession& e) { e.layer(things(), true); }); }, pictures, {}},
                 {TRANS("To back"), [this, things] { editor_.edit([&](EditSession& e) { e.layer(things(), false); }); }, pictures, {}}});
}

void EditPane::thingForm(EditSession& s, Thing thing) {
  const auto kind = editor_.kindOf(thing);
  const auto look = [this] { return editor_.session()->look(); };
  form_.title([this, thing] { return editor_.nameOf(thing); }, Editor::kindName(kind));
  if (thing.kind == Thing::Kind::Text) {
    form_.text(TRANS("Text"),
               [this, thing] {
                 const auto* t = editor_.session()->text(thing.id);
                 return t != nullptr ? str(t->text) : juce::String();
               },
               [this, thing](const juce::String& words) {
                 editor_.edit([&](EditSession& e) { e.label(thing.id, "Text", [&](OrganEdits::Label& l) { l.text = words.replace("\r\n", "\n").toStdString(); }); });
               },
               2);
    const auto style = [this, thing]() -> TextStyle {
      const auto l = editor_.session()->look();
      const auto* t = editor_.session()->text(thing.id);
      const auto it = t != nullptr ? l->textStyles.find(t->styleId) : l->textStyles.end();
      return it != l->textStyles.end() ? it->second : TextStyle();
    };
    const auto change = [this, thing](const char* what, const std::function<void(OrganEdits::Label&)>& f, const char* merge = "") {
      editor_.edit([&](EditSession& e) { e.label(thing.id, what, f, merge); });
    };
    static const juce::StringArray faces = juce::Font::findAllTypefaceNames();
    const auto faceOf = [style] {
      const auto st = style();
      const auto& f = !st.faceWindows.empty() ? st.faceWindows : !st.faceLinux.empty() ? st.faceLinux : st.faceMac;
      return f.empty() ? juce::String("Arial") : str(f);
    };
    form_.choice(TRANS("Font"),
                 [faceOf] {
                   Form::Choices all;
                   for (int i = 0; i < faces.size(); ++i) all.emplace_back(i + 2, faces[i]);
                   // One this computer does not have stays in the file.
                   if (!faces.contains(faceOf(), true)) all.insert(all.begin(), {1, faceOf()});
                   return all;
                 },
                 [faceOf] { return faces.indexOf(faceOf(), true) >= 0 ? faces.indexOf(faceOf(), true) + 2 : 1; },
                 [change](int i) {
                   if (i >= 2) change("Font", [&](OrganEdits::Label& l) { l.font = faces[i - 2].toStdString(); });
                 });
    form_.numbers({{TRANS("Size"), 4, 400, [style] { return std::optional<int>(style().sizePx > 0 ? style().sizePx : 10); },
                    [change](int v) { change("Size", [&](OrganEdits::Label& l) { l.size = v; }, "size"); }, {}}});
    form_.toggles(TRANS("Style"), {{TRANS("Bold"), [style] { return style().weightCode >= 3; }, [change](bool on) { change("Bold", [&](OrganEdits::Label& l) { l.bold = on; }); }, {}},
                                   {TRANS("Italic"), [style] { return style().italic; }, [change](bool on) { change("Italic", [&](OrganEdits::Label& l) { l.italic = on; }); }, {}}});
    form_.colour(TRANS("Colour"),
                 [style] {
                   const auto st = style();
                   return juce::Colour(static_cast<juce::uint8>(st.red), static_cast<juce::uint8>(st.green), static_cast<juce::uint8>(st.blue));
                 },
                 [change](juce::Colour c) { change("Colour", [&](OrganEdits::Label& l) { l.colour = static_cast<int>(c.getARGB() & 0xffffffu); }, "colour"); });
    form_.choice(TRANS("Align"), [] { return Form::Choices{{1, TRANS("Left")}, {3, TRANS("Centre")}, {2, TRANS("Right")}}; },
                 [style] { const int a = style().hAlignCode; return a == 1 || a == 2 ? a : 3; },
                 [change](int v) { change("Align", [&](OrganEdits::Label& l) { l.across = v; }); });
  } else if (kind == Editor::Kind::Stop) {
    const Id stop = s.stopOf(thing.id);
    form_.text(TRANS("Name"),
               [look, stop] {
                 const auto l = look();
                 const auto it = l->stops.find(stop);
                 return it != l->stops.end() ? str(it->second.name) : juce::String();
               },
               [this, stop](const juce::String& t) { editor_.edit([&](EditSession& e) { e.renameStop(stop, t.toStdString()); }); });
    const auto ids = divisionsOf(*s.look(), s.look()->stops.at(stop).divisionId);
    form_.choice(TRANS("Division"),
                 [look, ids] {
                   Form::Choices all;
                   const auto l = look();
                   for (size_t i = 0; i < ids.size(); ++i) {
                     const auto it = l->divisions.find(ids[i]);
                     all.emplace_back(static_cast<int>(i) + 1, it != l->divisions.end() ? str(it->second.name) : juce::String());
                   }
                   return all;
                 },
                 [look, ids, stop] {
                   const auto l = look();
                   const auto it = l->stops.find(stop);
                   return it == l->stops.end() ? 0 : static_cast<int>(std::find(ids.begin(), ids.end(), it->second.divisionId) - ids.begin()) + 1;
                 },
                 [this, ids, stop](int i) { editor_.edit([&](EditSession& e) { e.toDivision(stop, ids[static_cast<size_t>(i - 1)]); }); });
    listenRow();
    rankRows(stop);
  } else if (const Id sw = s.switchOf(thing.id); thing.kind == Thing::Kind::Picture && sw != 0) {
    form_.text(TRANS("Name"),
               [look, sw] {
                 const auto l = look();
                 const auto it = l->switches.find(sw);
                 return it != l->switches.end() ? str(it->second.name) : juce::String();
               },
               [this, sw](const juce::String& t) { editor_.edit([&](EditSession& e) { e.renameSwitch(sw, t.toStdString()); }); });
  } else if (const Id control = s.controlOf(thing.id); thing.kind == Thing::Kind::Picture && control != 0) {
    form_.text(TRANS("Name"),
               [look, control] {
                 const auto l = look();
                 const auto it = l->continuousControls.find(control);
                 return it != l->continuousControls.end() ? str(it->second.name) : juce::String();
               },
               [this, control](const juce::String& t) { editor_.edit([&](EditSession& e) { e.renameControl(control, t.toStdString()); }); });
  }
  if (thing.kind == Thing::Kind::Picture) form_.heading(TRANS("Look"));
  if (thing.kind == Thing::Kind::Picture) pictureRow({thing.id});
  placeRows(thing);
  commonRows();
}

void EditPane::severalForm(EditSession& s) {
  const auto& things = editor_.marked();
  const int count = static_cast<int>(things.size());
  form_.title([count] { return TRANS("%1 selected").replace("%1", juce::String(count)); }, {});
  const auto stops = editor_.stopsInHand();
  if (!stops.empty()) {
    const auto ids = divisionsOf(*s.look());
    const auto look = [this] { return editor_.session()->look(); };
    form_.choice(TRANS("Division"),
                 [look, ids] {
                   Form::Choices all;
                   const auto l = look();
                   for (size_t i = 0; i < ids.size(); ++i) all.emplace_back(static_cast<int>(i) + 1, str(l->divisions.at(ids[i]).name));
                   return all;
                 },
                 [look, ids, stops] {
                   const auto l = look();
                   Id one = 0;
                   for (const Id stop : stops)
                     if (const auto it = l->stops.find(stop); it != l->stops.end()) {
                       if (one != 0 && it->second.divisionId != one) return 0;
                       one = it->second.divisionId;
                     }
                   const auto at = std::find(ids.begin(), ids.end(), one);
                   return at != ids.end() ? static_cast<int>(at - ids.begin()) + 1 : 0;
                 },
                 [this, ids, stops](int i) {
                   editor_.edit([&](EditSession& e) {
                     e.together([&] {
                       for (const Id stop : stops) e.toDivision(stop, ids[static_cast<size_t>(i - 1)]);
                     });
                   });
                 });
    listenRow();
    const auto ranks = [this, stops] {
      EditSession::Ranks all;
      for (const Id stop : stops)
        for (size_t i = 0; i < editor_.session()->parts(stop).size(); ++i) all.emplace_back(stop, i);
      return all;
    };
    if (!ranks().empty()) {
      const auto level = [this, ranks] {
        const auto all = ranks();
        return all.empty() ? 0.0 : editor_.session()->parts(all.front().first)[all.front().second].made.gain.value_or(0.0);
      };
      form_.slider(TRANS("Level"), -40.0, 20.0, 0.5, 0.0, " dB", level,
                   [this, ranks, level](double v) {
                     const double by = v - level();
                     editor_.edit([&](EditSession& e) {
                       e.sound(ranks(), "Level", [&](OrganEdits::Rank& r) {
                         const double to = std::clamp(r.gain.value_or(0.0) + by, -40.0, 20.0);
                         r.gain = to != 0.0 ? std::optional<double>(to) : std::nullopt;
                       }, "levels");
                     });
                   },
                   [this] { if (auto* e = editor_.session()) e->settle(); }, TRANS("Changes the level of all of them by the same amount."));
    }
    std::vector<Form::Button> row{{TRANS("Choose stop"), [this] { choose(Chooser::What::Other); }, {}, TRANS("Replaces the name and the pipes with those of another stop.")}};
    if (editor_.processor().extension() != nullptr && std::any_of(stops.begin(), stops.end(), [&](Id stop) { return isSynthetic(s, stop); }))
      row.insert(row.begin(), soundButton([this] { showSound(); }));
    form_.buttons(std::move(row));
    if (editor_.canMatch()) form_.buttons({matchButton()});
  }
  pictureRow(editor_.alike(things));
  using L = Editor::Line;
  const auto line = [this](L l) { return [this, l] { editor_.align(l); }; };
  form_.heading(TRANS("Align"));
  form_.buttons({{TRANS("Left"), line(L::Left), {}, {}}, {TRANS("Centre"), line(L::Centre), {}, {}}, {TRANS("Right"), line(L::Right), {}, {}}});
  form_.buttons({{TRANS("Top"), line(L::Top), {}, {}}, {TRANS("Middle"), line(L::Middle), {}, {}}, {TRANS("Bottom"), line(L::Bottom), {}, {}}});
  form_.buttons({{TRANS("Space across"), line(L::Across), {}, {}}, {TRANS("Space down"), line(L::Down), {}, {}}});
  form_.heading(TRANS("Position"));
  commonRows();
}

}  // namespace mp::editor
