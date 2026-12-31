#include "Editor.h"

#include "InstallEditor.h"
#include "OrganFile.h"

#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_audio/SettingsArchive.h"
#include "../mp_ui/Ui.h"

#include <algorithm>
#include <unordered_map>
#include <cmath>
#include <tuple>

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
  // The knob may stand some switches away from what it works.
  std::unordered_map<Id, std::vector<Id>> into;
  for (const auto& l : model.switchLinkages)
    if (l.sourceSwitchId != 0) into[l.destSwitchId].push_back(l.sourceSwitchId);
  for (auto* all : {&couplers_, &tremulants_}) {
    all->erase(0);
    std::vector<Id> from(all->begin(), all->end());
    while (!from.empty()) {
      const auto it = into.find(from.back());
      from.pop_back();
      if (it == into.end()) continue;
      for (const Id sw : it->second)
        if (model.keyboardKeys.count(sw) == 0 && all->insert(sw).second) from.push_back(sw);
    }
  }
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
  session_->follow = [this](OrganEdits& e) { return follow(e); };
  console().onRebuilt = [this] {
    layer_.refresh();
    if (std::exchange(shownPage_, page()) != page()) pane_.rebuild();
    else pane_.refresh();
  };
  shownPage_ = page();
  show();
  pane_.rebuild();
  if (layer_.isShowing()) layer_.grabKeyboardFocus();
}

void Editor::stop() {
  if (!isOn()) return;
  setPlaying(false);
  layer_.mark({});
  console().onRebuilt = nullptr;
  // The library's pictures that only the undo might have wanted again.
  if (const auto file = fileOf(proc_); file != juce::File() && pathOf(file.getParentDirectory()) == madeIn_) {
    for (const auto& [n, image] : proc_.organModel().edited->edits.images)
      for (const auto& name : image.files) named_.erase(name);
    for (const auto& name : named_) file.getSiblingFile(str(name)).deleteFile();
  }
  made_.clear();
  named_.clear();
  session_.reset();
  console().showLook(nullptr);
  layer_.refresh();
  window_.consoleEdited();
}

void Editor::show() {
  makePictures();
  console().showLook(session_->look());
  window_.consoleEdited();
  layer_.refresh();
  pane_.refresh();
}

bool Editor::follow(OrganEdits& e) {
  bool more = false;
  for (auto& [n, el] : e.elements) {
    const auto had = el.image.added ? e.images.find(el.image.n) : e.images.end();
    if (had == e.images.end()) continue;
    const auto was = Art::of(had->second.library);
    if (!was || Library::style(was->style)->what == Library::For::Plain) continue;
    const Id id = el.base != 0 ? el.base : editId(EditKind::Element, n);
    const auto* in = session_->picture(id);
    if (in == nullptr) continue;
    auto art = *was;
    art.name = session_->nameOf(id);
    if (in->widthPx > 0 && in->heightPx > 0) art = Library::sizedTo(art, in->widthPx, in->heightPx);
    if (art.keys() == was->keys()) continue;
    el.image = EditSession::imageIn(e, library_.image(art));
    const auto size = Library::sizeOf(art);
    el.at[0].width = size.x;
    el.at[0].height = size.y;
    more = true;
  }
  if (more) EditSession::sweep(e);
  return more;
}

void Editor::makePictures() {
  if (madeIn_ != session_->folder()) made_.clear();
  madeIn_ = session_->folder();
  std::vector<Art> wanted;
  std::vector<std::string> files;
  for (const auto& [n, image] : session_->edits().images)
    if (const auto art = Art::of(image.library); art && !image.files.empty() && made_.count(image.files[0]) == 0) {
      wanted.push_back(*art);
      files.push_back(image.files[0]);
      named_.insert(image.files.begin(), image.files.end());
    }
  if (wanted.empty()) return;
  if (const auto done = library_.write(wanted, juce::File(str(madeIn_))); done.failed()) {
    tell(TRANS("Could not save"), done.getErrorMessage());
    return;
  }
  made_.insert(files.begin(), files.end());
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

void Editor::marksChanged() { pane_.choosePicture(false); }

void Editor::open(Thing) { pane_.focusName(); }

Editor::Kind Editor::kindOf(Thing thing) const {
  if (thing.kind == Thing::Kind::Text) return Kind::Text;
  if (thing.kind == Thing::Kind::Keyboard) return Kind::Manual;
  if (session_ == nullptr) return Kind::Picture;
  const Id sw = session_->switchOf(thing.id), stop = session_->stopOf(thing.id);
  // A set may list its couplers among the stops.
  if (stop != 0 && ((couplers_.count(sw) == 0 && tremulants_.count(sw) == 0) || session_->plays(stop))) return Kind::Stop;
  if (session_->controlOf(thing.id) != 0) return Kind::Shoe;
  if (sw == 0) return Kind::Picture;
  if (pistons_.count(sw) != 0) return Kind::Piston;
  if (tremulants_.count(sw) != 0) return Kind::Tremulant;
  if (couplers_.count(sw) != 0) return Kind::Coupler;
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
  const auto name = TRANS("Page %1").replace("%1", juce::String(console().pageCount() + 1)).toStdString();
  edit([&](EditSession& s) { made = s.addPage(name, art.getWidth(), art.getHeight(), layer_.backdrops()); });
  window_.showConsolePageOf(made);
  pane_.focusName();
}

void Editor::addPicture() {
  if (!isOn()) return;
  // A piece of wood, for its own picture to be chosen.
  const auto at = layer_.middle();
  Art art;
  art.style = "wood1";
  Thing made;
  edit([&](EditSession& s) {
    s.together([&] {
      EditRef image;
      s.change("New picture", [&](OrganEdits& e) { image = EditSession::imageIn(e, library_.image(art)); });
      made = s.addPicture(page(), image, at.x - 100, at.y - 75, 200, 150, true);
    });
  });
  layer_.mark({made});
  pane_.choosePicture();
}

void Editor::addMenu(juce::PopupMenu& m) const {
  m.addItem(20, TRANS("Text"));
  m.addItem(22, TRANS("Picture"));
  m.addItem(21, TRANS("Page"));
}

bool Editor::added(int item) {
  if (item == 20) return addText(), true;
  if (item == 21) return addPage(), true;
  if (item == 22) return addPicture(), true;
  return false;
}

void Editor::setPlaying(bool playing) {
  layer_.setPlaying(playing);
  pane_.refresh();
}

// ------------------------------------------------------------ the pictures

std::vector<Id> Editor::alike(const std::vector<Thing>& things) const {
  std::vector<Id> out;
  std::optional<Library::For> what;
  for (const auto& t : things) {
    if (t.kind != Thing::Kind::Picture) continue;
    const auto one = purposeOf(kindOf(t));
    if (!what) what = one;
    if (*what == one) out.push_back(t.id);
  }
  return out;
}

Library::For Editor::purposeOf(Kind kind) {
  return kind == Kind::Shoe ? Library::For::Control : kind == Kind::Picture || kind == Kind::Text || kind == Kind::Manual ? Library::For::Plain : Library::For::Switch;
}

EditSession::Picture Editor::pictureOf(Id instance) const {
  EditSession::Picture p;
  const auto* in = session_ != nullptr ? session_->picture(instance) : nullptr;
  if (in == nullptr) return p;
  p.image = in->imageSetFor(window_.consoleView().drawnLayout());
  p.like = instance;
  std::tie(p.on, p.off) = session_->framesOf(instance);
  return p;
}

std::optional<Art> Editor::artOf(Id instance) const {
  const auto* in = session_ != nullptr ? session_->picture(instance) : nullptr;
  if (in == nullptr) return std::nullopt;
  const auto& all = session_->edits().images;
  const auto it = all.find(editNumber(EditKind::Image, in->imageSetId));
  return it != all.end() ? Art::of(it->second.library) : std::nullopt;
}

Art Editor::artFor(const Library::Style& style, Id instance) const {
  Art a;
  a.style = style.id;
  a.width = style.width;
  a.height = style.height;
  const auto now = artOf(instance);
  const auto* had = now ? Library::style(now->style) : nullptr;
  double times = 1.0;
  if (had != nullptr && had->what == style.what) {
    // As large among its kind as the one before was among its own.
    times = static_cast<double>(now->width) / had->width;
    a.colour = now->colour;
    a.text = now->text;
  } else if (const auto box = layer_.boundsOf({Thing::Kind::Picture, instance}); !box.isEmpty()) {
    times = std::sqrt(static_cast<double>(box.getWidth()) * box.getHeight() / (static_cast<double>(style.width) * style.height));
  }
  times = juce::jlimit(0.25, 4.0, times);
  a.width = std::max(8, juce::roundToInt(a.width * times));
  a.height = std::max(8, juce::roundToInt(a.height * times));
  a.name = session_->nameOf(instance);
  return a;
}

void Editor::dress(const std::vector<Id>& things, const EditSession::Picture& picture) {
  const auto* like = session_ != nullptr ? session_->picture(picture.like) : nullptr;
  if (like == nullptr) return;
  const auto image = console().picture(picture.image, std::max(1, picture.off));
  edit([&](EditSession& s) {
    s.dress(things, [&](OrganEdits&, Id id) -> std::optional<EditSession::Dress> {
      EditSession::Dress d;
      d.image = refOf(EditKind::Image, picture.image);
      d.on = picture.on;
      d.off = picture.off;
      d.like = picture.like;
      d.tiled = like->tiles();
      const Thing thing{Thing::Kind::Picture, id};
      if (like->tiles()) {
        // It fills the place there is.
        const auto r = layer_.boundsOf(thing);
        d.whole = d.touch = {0, 0, r.getWidth(), r.getHeight()};
        return d;
      }
      d.whole = {0, 0, like->widthPx > 0 ? like->widthPx : image.getWidth(), like->heightPx > 0 ? like->heightPx : image.getHeight()};
      d.touch = d.whole;
      if (const auto set = s.look()->imageSets.find(picture.image); set != s.look()->imageSets.end() && set->second.hasClickArea() && d.whole.width == image.getWidth())
        d.touch = {set->second.clickLeftPx, set->second.clickTopPx, set->second.clickRightPx - set->second.clickLeftPx, set->second.clickBottomPx - set->second.clickTopPx};
      return d;
    }, layout());
  });
}

void Editor::dress(const std::vector<Id>& things, const std::function<Art(Id)>& art, const std::string& merge) {
  edit([&](EditSession& s) {
    s.dress(things, [&](OrganEdits& e, Id id) -> std::optional<EditSession::Dress> {
      const Art a = art(id);
      const auto* style = Library::style(a.style);
      if (style == nullptr) return std::nullopt;
      const auto image = library_.image(a);
      EditSession::Dress d;
      d.image = EditSession::imageIn(e, image);
      if (style->what == Library::For::Plain) {
        const auto r = layer_.boundsOf({Thing::Kind::Picture, id});
        d.whole = d.touch = {0, 0, r.getWidth(), r.getHeight()};
        d.tiled = true;
        return d;
      }
      d.tiled = false;
      const auto size = Library::sizeOf(a);
      const auto touch = Library::touchOf(image);
      d.whole = {0, 0, size.x, size.y};
      d.touch = {touch.getX(), touch.getY(), touch.getWidth(), touch.getHeight()};
      if (style->what == Library::For::Switch) {
        d.off = 1;
        d.on = 2;
        d.lettered = true;
      }
      return d;
    }, layout(), merge);
  });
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
    juce::PopupMenu add;
    addMenu(add);
    m.addSubMenu(TRANS("Add"), add);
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
    self->added(c);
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
