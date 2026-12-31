#include "EditPane.h"

#include "Editor.h"

#include "../mp_ui/Console.h"
#include "../mp_ui/Styles.h"

#include <algorithm>

namespace mp::editor {

namespace {

juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }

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
  add_.setText(TRANS("Add"), juce::dontSendNotification);
  addAndMakeVisible(add_);
  const std::pair<juce::String, std::function<void()>> adders[] = {{TRANS("Text"), [this] { editor_.addText(); }}, {TRANS("Page"), [this] { editor_.addPage(); }}};
  for (const auto& [text, press] : adders) {
    adders_.push_back(std::make_unique<juce::TextButton>());
    button(*adders_.back(), text, {}, press);
  }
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
  std::vector<juce::Component*> adders{&add_};
  for (const auto& b : adders_) adders.push_back(b.get());
  across(r.removeFromTop(26).reduced(12, 0), adders);
  r.removeFromTop(9);
  scroll_.setBounds(r);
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
  form_.refresh();
}

void EditPane::handleAsyncUpdate() {
  auto* s = editor_.session();
  form_.clear();
  if (s == nullptr) return;
  const auto& marked = editor_.marked();
  if (marked.empty()) pageForm(*s);
  else if (marked.size() == 1) thingForm(*s, marked[0]);
  else severalForm(*s);
  refresh();
  resized();
  scroll_.setViewPosition(0, 0);
  if (std::exchange(focusName_, false)) form_.focusFirst();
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
  placeRows(thing);
  commonRows();
}

void EditPane::severalForm(EditSession& s) {
  const auto& things = editor_.marked();
  const int count = static_cast<int>(things.size());
  form_.title([count] { return TRANS("%1 selected").replace("%1", juce::String(count)); }, {});
  std::vector<Id> stops;
  for (const auto& t : things)
    if (t.kind == Thing::Kind::Picture)
      if (const Id stop = s.stopOf(t.id); stop != 0) stops.push_back(stop);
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
  }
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
