#include "Editor.h"

#include "InstallEditor.h"
#include "OrganFile.h"

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_audio/SettingsArchive.h"
#include "../mp_ui/Ui.h"

#include <algorithm>
#include <limits>

namespace mp::editor {

namespace {

juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }
std::string pathOf(const juce::File& f) { return f.getFullPathName().replaceCharacter('\\', '/').toStdString(); }

// The settings, MIDI map and combinations of the organ it is made from, for
// an organ that has none yet.
void inherit(const juce::String& from, const juce::String& to) {
  const auto root = MasterpieceProcessor::settingsRoot();
  if (from.isEmpty() || to.isEmpty() || from == to || !settings::organFiles(root, to).isEmpty()) return;
  for (const auto& path : settings::organFiles(root, from)) {
    const auto source = root.getChildFile(path), target = root.getChildFile(path.replace(from, to));
    if (target == source || !target.getParentDirectory().createDirectory()) continue;
    if (!path.endsWith(".mporgan")) {
      source.copyFileTo(target);
      continue;
    }
    // The name and the file it says are the other organ's.
    juce::StringArray lines, own;
    lines.addLines(source.loadFileAsString());
    for (const auto& line : lines)
      if (!line.startsWith("organname ") && !line.startsWith("definition ")) own.add(line);
    target.replaceWithText(own.joinIntoString("\n"), false, false, "\n");
  }
}

}  // namespace

Editor::Editor(mp::ui::MasterpieceEditor& window, MasterpieceProcessor& proc)
    : window_(window), proc_(proc), layer_(*this, window.consoleView()), pane_(*this), draft_(mp::dataFolder().getChildFile("editor").getChildFile("draft")) {
  reopen = [this](const juce::File& organ) { window_.loadOrgan(organ); };
}

Editor::~Editor() {
  masterReference.clear();
  if (session_ != nullptr) console().onRebuilt = nullptr;
}

mp::ui::ConsoleView& Editor::console() { return window_.consoleView(); }
Id Editor::page() const { return window_.consoleView().currentPageId(); }
int Editor::layout() const { return window_.consoleView().drawnLayout(); }

// ------------------------------------------------------------- on and off

void Editor::toggle() {
  if (isOn()) leave({});
  else start();
}

void Editor::newOrgan() {}

void Editor::start() {
  if (isOn() || !proc_.loadedOrganFile().existsAsFile()) return;
  const auto& model = proc_.organModel();
  couplers_.clear();
  tremulants_.clear();
  pistons_.clear();
  for (const auto& a : model.keyActions) couplers_.insert(a.conditionSwitchId);
  for (const auto& [id, t] : model.tremulants) tremulants_.insert(t.controllingSwitchId);
  for (const auto& [id, c] : model.combinations) pistons_.insert(c.activatingSwitchId);
  session_ = openSession(proc_, [this](Thing t) -> std::optional<Box> {
    const auto r = layer_.boundsOf(t);
    if (r.isEmpty()) return std::nullopt;
    return Box{r.getX(), r.getY(), r.getWidth(), r.getHeight()};
  });
  if (fileOf(proc_) == juce::File()) {
    draft_.deleteRecursively();
    session_->moveTo(pathOf(draft_));
  }
  console().onRebuilt = [this] {
    layer_.refresh();
    pane_.rebuild();
  };
  show();
  pane_.rebuild();
  if (layer_.isShowing()) layer_.grabKeyboardFocus();
}

void Editor::stop() {
  if (!isOn()) return;
  layer_.mark({});
  console().onRebuilt = nullptr;
  session_.reset();
  console().showLook(nullptr);
  layer_.refresh();
  window_.consoleEdited();
}

void Editor::show() {
  console().showLook(session_->look());
  window_.consoleEdited();
  layer_.refresh();
  pane_.refresh();
}

void Editor::edit(const std::function<void(EditSession&)>& f) {
  if (!isOn() || reopening_) return;
  const int before = session_->version();
  f(*session_);
  if (session_->version() != before) show();
}

void Editor::leave(std::function<void()> then) {
  if (!isOn()) {
    if (then) then();
    return;
  }
  if (!session_->changed()) {
    stop();
    if (then) then();
    return;
  }
  if (std::exchange(asking_, true)) return;
  juce::WeakReference<Editor> self(this);
  juce::AlertWindow::showYesNoCancelBox(
      juce::MessageBoxIconType::QuestionIcon, TRANS("Save the changes?"), str(proc_.organModel().organName), TRANS("Save"), TRANS("Discard"), TRANS("Cancel"), &window_,
      juce::ModalCallbackFunction::create([self, then](int answer) {
        if (self == nullptr) return;
        self->asking_ = false;
        if (answer == 0) return;
        if (answer == 2) {
          self->stop();
          if (then) then();
          return;
        }
        const auto end = [self, then](bool saved) {
          if (self == nullptr || !saved) return;
          self->stop();
          if (then) then();
        };
        const auto file = fileOf(self->proc_);
        // With another organ to open or the program to close, the saved one
        // is not opened again first.
        if (file != juce::File()) self->saveTo(file, !then, end);
        else self->askName([self, then, end](juce::String name) {
          if (self == nullptr) return;
          christen(*self->session_, name);
          self->saveTo(freeFileFor(self->proc_.organsFolder(), name), !then, end);
        });
      }));
}

void Editor::loadEnded(bool ok) {
  if (!isOn()) {
    reopening_ = false;
    return;
  }
  if (std::exchange(reopening_, false)) {
    if (ok) session_->opened();
    show();
    pane_.rebuild();
    if (!markAfter_.empty()) layer_.mark(std::exchange(markAfter_, {}));
    if (auto then = std::exchange(afterLoad_, nullptr)) then(ok);
    return;
  }
  // Another organ is there.
  stop();
}

// ------------------------------------------------------------------ saving

void Editor::tell(const juce::String& title, const juce::String& text) {
  juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, text, {}, &window_);
}

void Editor::askName(std::function<void(juce::String)> then) {
  auto* w = new juce::AlertWindow(TRANS("Save organ"), TRANS("The changed organ gets a name of its own. The installed organ stays as it is."),
                                  juce::MessageBoxIconType::NoIcon, &window_);
  w->addTextEditor("name", TRANS("%1 edited").replace("%1", str(proc_.organModel().organName)), TRANS("Name"));
  w->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
  w->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  if (auto* field = w->getTextEditor("name")) field->selectAll();
  w->enterModalState(true, juce::ModalCallbackFunction::create([w, then = std::move(then)](int answer) {
                       const auto name = w->getTextEditorContents("name").trim();
                       if (answer == 1 && name.isNotEmpty()) then(name);
                     }),
                     true);
}

void Editor::save(std::function<void(bool)> then) {
  if (!isOn() || reopening_) return;
  session_->settle();
  const auto file = fileOf(proc_);
  if (file != juce::File()) {
    if (session_->changed()) saveTo(file, true, std::move(then));
    else if (then) then(true);
    return;
  }
  juce::WeakReference<Editor> self(this);
  askName([self, then](juce::String name) {
    if (self != nullptr) self->saveAs(name, then);
  });
}

void Editor::saveAs(const juce::String& name, std::function<void(bool)> then) {
  if (!isOn() || reopening_) return;
  christen(*session_, name);
  saveTo(freeFileFor(proc_.organsFolder(), name), true, std::move(then));
}

void Editor::saveTo(const juce::File& to, bool reload, std::function<void(bool)> then) {
  const bool other = fileOf(proc_) != to;
  if (const auto done = writeOrgan(*session_, to, fileOf(proc_)); done.failed()) {
    tell(TRANS("Could not save"), done.getErrorMessage());
    if (then) then(false);
    return;
  }
  if (other) {
    proc_.saveEverythingPending();
    inherit(juce::String(proc_.organKey()), juce::String(MasterpieceProcessor::organKeyFor(to)));
  }
  const bool sounds = other || session_->soundsOther();
  if (!sounds) {
    proc_.takeLook(*session_->look(), session_->edits());
    window_.namesChanged();
  }
  pane_.refresh();
  if (!reload || !sounds) {
    if (then) then(true);
    return;
  }
  reopening_ = true;
  afterLoad_ = std::move(then);
  markAfter_ = layer_.marked();
  reopen(to);
}

// ------------------------------------------------------------- the console

void Editor::marksChanged() { pane_.rebuild(); }

void Editor::open(Thing) { pane_.focusName(); }

Editor::Kind Editor::kindOf(Thing thing) const {
  if (thing.kind == Thing::Kind::Text) return Kind::Text;
  if (thing.kind == Thing::Kind::Keyboard) return Kind::Manual;
  if (session_ == nullptr) return Kind::Picture;
  if (session_->stopOf(thing.id) != 0) return Kind::Stop;
  if (session_->controlOf(thing.id) != 0) return Kind::Shoe;
  const Id sw = session_->switchOf(thing.id);
  if (sw == 0) return Kind::Picture;
  if (tremulants_.count(sw) != 0) return Kind::Tremulant;
  if (couplers_.count(sw) != 0) return Kind::Coupler;
  if (pistons_.count(sw) != 0) return Kind::Piston;
  return Kind::Switch;
}

juce::String Editor::kindName(Kind kind) {
  switch (kind) {
    case Kind::Stop: return TRANS("Stop");
    case Kind::Coupler: return TRANS("Coupler");
    case Kind::Tremulant: return TRANS("Tremulant");
    case Kind::Piston: return TRANS("Piston");
    case Kind::Shoe: return TRANS("Pedal");
    case Kind::Switch: return TRANS("Switch");
    case Kind::Picture: return TRANS("Picture");
    case Kind::Text: return TRANS("Text");
    case Kind::Manual: return TRANS("Keyboard");
  }
  return {};
}

juce::String Editor::nameOf(Thing thing) const {
  if (session_ == nullptr) return {};
  const auto look = session_->look();
  std::string name;
  if (thing.kind == Thing::Kind::Text) {
    if (const auto* t = session_->text(thing.id)) name = t->text;
  } else if (thing.kind == Thing::Kind::Keyboard) {
    if (const auto it = look->keyboards.find(thing.id); it != look->keyboards.end()) name = it->second.name;
  } else if (const Id stop = session_->stopOf(thing.id); stop != 0) {
    name = look->stops.at(stop).name;
  } else if (const auto sw = look->switches.find(session_->switchOf(thing.id)); sw != look->switches.end()) {
    name = sw->second.name;
  } else if (const auto c = look->continuousControls.find(session_->controlOf(thing.id)); c != look->continuousControls.end()) {
    name = c->second.name;
  } else if (const auto* in = session_->picture(thing.id); in != nullptr) {
    name = in->name;
  }
  return str(name).replaceCharacters("\r\n", "  ").trim();
}

void Editor::undo() {
  if (isOn() && !reopening_ && session_->undo()) show();
}

void Editor::redo() {
  if (isOn() && !reopening_ && session_->redo()) show();
}

void Editor::addText() {
  const auto at = layer_.middle();
  Thing made;
  edit([&](EditSession& s) { made = s.addText(page(), TRANS("Text").toStdString(), at.x, at.y); });
  layer_.mark({made});
  pane_.focusName();
}

void Editor::addPage() {
  if (!isOn()) return;
  const auto art = console().artworkBounds();
  Id made = 0;
  edit([&](EditSession& s) { made = s.addPage(TRANS("Page %1").replace("%1", juce::String(console().pageCount() + 1)).toStdString(), art.getWidth(), art.getHeight()); });
  window_.showConsolePageOf(made);
  pane_.focusName();
}

void Editor::duplicate(bool sameStop) {
  std::vector<Thing> made;
  // Beside the first: to the right by its own width, or under it where the
  // page ends.
  juce::Rectangle<int> all;
  for (const auto& t : marked()) all = all.getUnion(layer_.boundsOf(t));
  const auto art = console().artworkBounds();
  const bool right = all.getRight() + all.getWidth() + 8 <= art.getRight();
  edit([&](EditSession& s) { made = s.clone(marked(), right ? all.getWidth() + 8 : 0, right ? 0 : all.getHeight() + 8, sameStop); });
  if (!made.empty()) layer_.mark(std::move(made));
}

void Editor::remove() {
  const auto things = marked();
  if (!things.empty()) edit([&](EditSession& s) { s.remove(things); });
}

void Editor::align(Line line) {
  auto things = marked();
  if (things.size() < 2) return;
  juce::Rectangle<int> all;
  for (const auto& t : things) all = all.getUnion(layer_.boundsOf(t));
  std::vector<Way> ways;
  if (line == Line::Across || line == Line::Down) {
    const bool across = line == Line::Across;
    const auto from = [&](Thing t) { const auto b = layer_.boundsOf(t); return across ? b.getX() : b.getY(); };
    const auto size = [&](Thing t) { const auto b = layer_.boundsOf(t); return across ? b.getWidth() : b.getHeight(); };
    std::sort(things.begin(), things.end(), [&](Thing a, Thing b) { return from(a) < from(b); });
    int used = 0;
    for (const auto& t : things) used += size(t);
    const double gap = static_cast<double>((across ? all.getWidth() : all.getHeight()) - used) / static_cast<double>(things.size() - 1);
    double at = across ? all.getX() : all.getY();
    for (const auto& t : things) {
      const int by = juce::roundToInt(at) - from(t);
      ways.push_back({t, across ? by : 0, across ? 0 : by});
      at += size(t) + gap;
    }
  } else {
    for (const auto& t : things) {
      const auto b = layer_.boundsOf(t);
      int x = 0, y = 0;
      switch (line) {
        case Line::Left: x = all.getX() - b.getX(); break;
        case Line::Centre: x = all.getCentreX() - b.getCentreX(); break;
        case Line::Right: x = all.getRight() - b.getRight(); break;
        case Line::Top: y = all.getY() - b.getY(); break;
        case Line::Middle: y = all.getCentreY() - b.getCentreY(); break;
        case Line::Bottom: y = all.getBottom() - b.getBottom(); break;
        case Line::Across:
        case Line::Down: break;
      }
      ways.push_back({t, x, y});
    }
  }
  edit([&](EditSession& s) { s.move(ways, layout()); });
}

void Editor::menu(juce::Point<int> onScreen, juce::Point<int> onPage) {
  juce::PopupMenu m;
  const auto things = marked();
  if (things.empty()) {
    m.addItem(20, TRANS("Add text"));
    m.addItem(21, TRANS("Add page"));
    m.addSeparator();
    m.addItem(7, TRANS("Select all"));
    // The wood there, which a click goes past.
    if (layer_.at(onPage, true)) m.addItem(8, TRANS("Select background"));
  } else {
    const bool pictures = std::any_of(things.begin(), things.end(), [](Thing t) { return t.kind == Thing::Kind::Picture; });
    m.addItem(1, TRANS("Duplicate"));
    if (std::any_of(things.begin(), things.end(), [&](Thing t) { return kindOf(t) == Kind::Stop; })) m.addItem(9, TRANS("Second knob"));
    m.addItem(2, TRANS("Delete"));
    m.addSeparator();
    m.addItem(3, TRANS("To front"), pictures);
    m.addItem(4, TRANS("To back"), pictures);
    if (things.size() > 1) {
      juce::PopupMenu lines;
      const juce::String names[] = {TRANS("Left"), TRANS("Centre"), TRANS("Right"), TRANS("Top"), TRANS("Middle"), TRANS("Bottom"), TRANS("Space across"), TRANS("Space down")};
      for (int i = 0; i < 8; ++i) {
        if (i == 3 || i == 6) lines.addSeparator();
        lines.addItem(30 + i, names[i]);
      }
      m.addSubMenu(TRANS("Align"), lines);
    }
    if (console().pageCount() > 1) {
      juce::PopupMenu pages;
      for (int i = 0; i < console().pageCount(); ++i) pages.addItem(100 + i, console().pageName(i), console().pageId(i) != page());
      m.addSubMenu(TRANS("To page"), pages);
    }
  }
  juce::WeakReference<Editor> self(this);
  m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({onScreen, onScreen + juce::Point<int>(1, 1)}), [self, things, onPage](int c) {
    if (self == nullptr || c == 0 || !self->isOn()) return;
    if (c == 1) self->duplicate();
    if (c == 9) self->duplicate(true);
    if (c == 2) self->remove();
    if (c == 3 || c == 4) self->edit([&](EditSession& s) { s.layer(things, c == 3); });
    if (c == 7) self->layer_.markAll();
    if (c == 8)
      if (const auto wood = self->layer_.at(onPage, true)) self->layer_.mark({*wood});
    if (c == 20) self->addText();
    if (c == 21) self->addPage();
    if (c >= 30 && c < 38) self->align(static_cast<Line>(c - 30));
    if (c >= 100) {
      const Id to = self->console().pageId(c - 100);
      self->edit([&](EditSession& s) { s.toPage(things, to); });
    }
  });
}

bool Editor::keyPressed(const juce::KeyPress& key) {
  if (!isOn()) return false;
  const auto mods = key.getModifiers();
  const int code = key.getKeyCode();
  if (mods.isCommandDown() && !mods.isAltDown()) {
    const auto letter = juce::CharacterFunctions::toLowerCase(static_cast<juce::juce_wchar>(code));
    if (letter == 'z') return mods.isShiftDown() ? redo() : undo(), true;
    if (letter == 'y') return redo(), true;
    if (letter == 's') return save(), true;
    if (letter == 'd') return duplicate(), true;
    if (letter == 'a') return layer_.markAll(), true;
    return false;
  }
  const int by = mods.isShiftDown() ? 10 : 1;
  if (!marked().empty()) {
    if (key.isKeyCode(juce::KeyPress::leftKey)) return layer_.nudge({-by, 0}), true;
    if (key.isKeyCode(juce::KeyPress::rightKey)) return layer_.nudge({by, 0}), true;
    if (key.isKeyCode(juce::KeyPress::upKey)) return layer_.nudge({0, -by}), true;
    if (key.isKeyCode(juce::KeyPress::downKey)) return layer_.nudge({0, by}), true;
    if (key.isKeyCode(juce::KeyPress::deleteKey) || key.isKeyCode(juce::KeyPress::backspaceKey)) return remove(), true;
    if (key.isKeyCode(juce::KeyPress::escapeKey)) return layer_.mark({}), true;
    if (key.isKeyCode(juce::KeyPress::returnKey) || key.isKeyCode(juce::KeyPress::F2Key)) return pane_.focusName(), true;
  }
  return false;
}

void install() {
  mp::ui::editMaker() = [](mp::ui::MasterpieceEditor& window, MasterpieceProcessor& proc) -> std::unique_ptr<mp::ui::EditTool> {
    return std::make_unique<Editor>(window, proc);
  };
}

}  // namespace mp::editor
