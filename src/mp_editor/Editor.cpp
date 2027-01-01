#include "Editor.h"

#include "InstallEditor.h"
#include "Layouts.h"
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
    : window_(window),
      proc_(proc),
      layer_(*this, window.consoleView()),
      pane_(*this),
      catalogue_(mp::dataFolder().getChildFile("editor").getChildFile("organs"),
                 [this] {
                   fillShelves();
                   if (auto* list = pane_.chooser()) list->refresh();
                 }),
      draft_(mp::dataFolder().getChildFile("editor").getChildFile("draft")) {
  reopen = [this](const juce::File& organ) { window_.loadOrgan(organ); };
}

Editor::~Editor() {
  listen(false);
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

void Editor::newOrgan() {
  if (!reopening_ && !asking_) askNew();
}

void Editor::askNew() {
  readReady();
  const auto kinds = kindsOf(panels_);
  const auto free = freeFileFor(proc_.organsFolder(), TRANS("New organ"));
  auto* w = new juce::AlertWindow(TRANS("New organ"), {}, juce::MessageBoxIconType::NoIcon, &window_);
  w->addTextEditor("name", free.getFileNameWithoutExtension(), TRANS("Name"));
  juce::StringArray stops{TRANS("Sample knobs")}, manuals;
  for (const auto& [name, count] : kinds) stops.add(str(name));
  for (int i = 1; i <= NewOrgan::kMostManuals; ++i) manuals.add(juce::String(i));
  w->addComboBox("stops", stops, TRANS("Stops"));
  w->addComboBox("manuals", manuals, TRANS("Manuals"));
  w->addComboBox("keys", {"61", "58", "56", "54"}, TRANS("Keys"));
  w->addComboBox("pedal", {"32", "30", "27", TRANS("None")}, TRANS("Pedal"));
  w->getComboBoxComponent("manuals")->setSelectedItemIndex(1, juce::dontSendNotification);
  w->getComboBoxComponent("stops")->onChange = [w, kinds] {
    const int i = w->getComboBoxComponent("stops")->getSelectedItemIndex() - 1;
    if (i >= 0) w->getComboBoxComponent("manuals")->setSelectedItemIndex(std::min(kinds[static_cast<size_t>(i)].second, NewOrgan::kMostManuals) - 1);
  };
  w->addButton(TRANS("Create"), 1, juce::KeyPress(juce::KeyPress::returnKey));
  w->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  w->getTextEditor("name")->selectAll();
  juce::WeakReference<Editor> self(this);
  w->enterModalState(true, juce::ModalCallbackFunction::create([self, w, kinds](int answer) {
                       NewOrgan what;
                       what.name = w->getTextEditorContents("name").trim();
                       if (self == nullptr || answer != 1 || what.name.isEmpty()) return;
                       const auto index = [w](const char* box) { return w->getComboBoxComponent(box)->getSelectedItemIndex(); };
                       if (const int i = index("stops") - 1; i >= 0) what.kind = kinds[static_cast<size_t>(i)].first;
                       what.manuals = index("manuals") + 1;
                       what.keys = w->getComboBoxComponent("keys")->getText().getIntValue();
                       what.pedalKeys = w->getComboBoxComponent("pedal")->getText().getIntValue();
                       self->leave([self, what] {
                         if (self != nullptr) self->makeNew(what);
                       });
                     }),
                     true);
}

void Editor::makeNew(const NewOrgan& what) {
  readReady();
  const auto file = freeFileFor(proc_.organsFolder(), what.name);
  juce::MouseCursor::showWaitCursor();
  const auto done = makeOrgan(what, panels_, library_, file);
  juce::MouseCursor::hideWaitCursor();
  if (done.failed()) {
    file.getParentDirectory().deleteRecursively();
    tell(TRANS("Could not save"), done.getErrorMessage());
    return;
  }
  next_ = file;
  reopen(file);
}

void Editor::start() {
  if (isOn() || !proc_.loadedOrganFile().existsAsFile()) return;
  const auto& model = proc_.organModel();
  couplers_.clear();
  tremulants_.clear();
  pistons_.clear();
  for (const auto& a : model.keyActions) couplers_.insert(a.conditionSwitchId);
  for (const auto& [id, t] : model.tremulants) tremulants_.insert(t.controllingSwitchId);
  for (const auto& [id, c] : model.combinations) pistons_.insert(c.activatingSwitchId);
  for (const auto& [id, sw] : model.switches)
    if (sw.asgnCode == 12) pistons_.insert(id);  // Set
  // The knob may stand some switches away from what it works.
  std::unordered_map<Id, std::vector<Id>> into;
  for (const auto& l : model.switchLinkages)
    if (l.sourceSwitchId != 0) into[l.destSwitchId].push_back(l.sourceSwitchId);
  for (auto* all : {&couplers_, &tremulants_, &pistons_}) {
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
  room_ = {session_->edits().reverbSeconds, session_->edits().reverbWidth};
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
  listen(false);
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
  grounds_.clear();
  churches_.clear();
  // What was heard of it, but is not in the organ's file.
  const auto edited = proc_.organModel().edited;
  const OrganEdits none;
  proc_.hearEdits(edited != nullptr ? edited->edits : none);
  stopTimer();
  hearRoom(edited != nullptr ? edited->edits : none);
  session_.reset();
  console().showLook(nullptr);
  layer_.refresh();
  window_.consoleEdited();
}

void Editor::hear() {
  const auto& things = marked();
  const auto& edits = session_->edits();
  proc_.hearEdits(edits, things.size() == 1 && things[0].kind == Thing::Kind::Picture ? session_->stopOf(things[0].id) : 0);
  if (room_ != std::pair(edits.reverbSeconds, edits.reverbWidth)) startTimer(200);
  // Other ranks, or the same ones on other keys.
  if (listening_ && heard() != proc_.voicingTarget()) listen(true);
}

Id Editor::loadedRank(const EditSession::Part& part) const {
  const auto& ranks = proc_.organModel().ranks;
  if (const Id own = idOf(EditKind::Rank, part.rank); ranks.count(own) != 0) return own;
  // A copy sounds on the rank it is a copy of.
  return part.source.name.empty() && ranks.count(part.made.rank) != 0 ? part.made.rank : 0;
}

VoicingTarget Editor::heard() const {
  VoicingTarget out;
  if (!isOn() || reopening_) return out;
  // A stop that waits for a save too, as far as its pipes are loaded.
  for (const Id stop : stopsInHand())
    for (const auto& p : session_->parts(stop))
      if (const Id rank = loadedRank(p); rank != 0) {
        out.ranks.push_back(rank);
        out.keys.push_back({p.firstKey, p.firstKey + p.keys - 1, p.shift});
      }
  return out;
}

void Editor::listen(bool on) {
  const auto to = on ? heard() : VoicingTarget();
  if (to.ranks.empty()) {
    if (std::exchange(listening_, false)) {
      keyWatch_.stopTimer();
      proc_.setTestNote(false);
      proc_.setVoicingTarget(before_);
    }
    pane_.refresh();
    return;
  }
  if (!listening_) before_ = proc_.voicingTarget();
  proc_.setVoicingTarget(to);
  if (!std::exchange(listening_, true)) proc_.setTestNote(true);
  setListenKey(listenKey_);
  keyWatch_.startTimerHz(10);
}

int Editor::listenKey() const {
  int key = listenKey_, off = 128;
  for (const auto& k : heard().keys) {
    const int near = std::clamp(listenKey_, k.first, std::max(k.first, k.last));
    if (std::abs(near - listenKey_) < off) off = std::abs(near - listenKey_), key = near;
  }
  return key;
}

void Editor::setListenKey(int key) {
  listenKey_ = std::clamp(key, 0, 127);
  if (listening_) proc_.playTestNote(listenKey());
  pane_.refresh();
}

void Editor::followKey() {
  const int now = proc_.testNoteKey();
  if (std::exchange(playedKey_, now) == now || now < 0 || now == listenKey()) return;
  listenKey_ = now;
  pane_.refresh();
}

void Editor::hearRoom(const OrganEdits& edits) {
  const std::pair now(edits.reverbSeconds, edits.reverbWidth);
  if (std::exchange(room_, now) == now) return;
  if (auto* own = proc_.extension()) own->hearRoom(now.first, now.second);
}

void Editor::timerCallback() {
  stopTimer();
  if (isOn()) hearRoom(session_->edits());
}

void Editor::show() {
  makePictures();
  console().showLook(session_->look());
  hear();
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
    const auto* style = was ? Library::style(was->style) : nullptr;
    if (style == nullptr || !style->sized) continue;
    const Id id = el.base != 0 ? el.base : editId(EditKind::Element, n);
    const auto* in = session_->picture(id);
    if (in == nullptr) continue;
    auto art = *was;
    if (style->lettered) art.name = session_->nameOf(id);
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
  const auto next = std::exchange(next_, juce::File());
  if (!isOn()) {
    reopening_ = false;
    if (ok && next != juce::File() && proc_.loadedOrganFile() == next) start();
    return;
  }
  if (std::exchange(reopening_, false)) {
    if (ok) session_->opened();
    if (ok) room_ = {session_->edits().reverbSeconds, session_->edits().reverbWidth};
    grounds_.clear();
    churches_.clear();
    show();
    pane_.rebuild();
    if (!markAfter_.empty()) layer_.mark(std::exchange(markAfter_, {}));
    if (const auto fresh = std::exchange(fresh_, {}); ok) {
      // How loud they are and how long they ring is only known now.
      auto came = guests();
      std::erase_if(came, [&](const Guest& g) { return fresh.count(g.rank) == 0; });
      match(came);
      if (!came.empty() && session_->changed()) saveTo(fileOf(proc_), false, {});
    }
    if (auto then = std::exchange(afterLoad_, nullptr)) then(ok);
    return;
  }
  // Another organ is there, with ranks of its own.
  before_ = {};
  stop();
}

// ------------------------------------------------------------------ saving

void Editor::tell(const juce::String& title, const juce::String& text) {
  juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, text, {}, &window_);
}

void Editor::askName(std::function<void(juce::String)> then) {
  auto* w = new juce::AlertWindow(TRANS("Save organ"), TRANS("Your changes are saved as a new organ. The installed organ stays unchanged."),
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
  fresh_.clear();
  for (const auto& [n, r] : session_->edits().ranks)
    if (r.source != 0 && !r.gain && !r.releaseDecay && proc_.organModel().ranks.count(editId(EditKind::Rank, n)) == 0) fresh_.insert(n);
  listen(false);
  reopening_ = true;
  afterLoad_ = std::move(then);
  markAfter_ = layer_.marked();
  reopen(to);
}

// ------------------------------------------------------------- the console

void Editor::marksChanged() {
  pane_.chose();
  pane_.showFields();
  if (listening_) listen(true);
}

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
    case Kind::Stop: return TRANS("Organ stop");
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

// --------------------------------------------------- new stops and panels

void Editor::readReady() {
  const auto* own = panels_.empty() ? proc_.extension() : nullptr;
  if (own == nullptr) return;
  panels_ = own->readyPanels();
  ready_ = readyShelves(panels_);
}

void Editor::gather() {
  if (!isOn()) return;
  readReady();
  auto organs = proc_.installedOrgans();
  organs.removeFirstMatchingValue(proc_.loadedOrganFile());
  if (const auto& edited = proc_.organModel().edited; edited != nullptr) organs.removeFirstMatchingValue(juce::File(str(edited->baseFile)));
  catalogue_.look(organs, proc_.sampleLibraries(), proc_.extension() != nullptr);
  own_ = ownShelf(*session_);
  fillShelves();
}

void Editor::fillShelves() {
  shelves_.assign(1, own_);
  shelves_.insert(shelves_.end(), ready_.begin(), ready_.end());
  shelves_.insert(shelves_.end(), catalogue_.shelves().begin(), catalogue_.shelves().end());
}

Id Editor::divisionHere() const {
  if (session_ == nullptr) return 0;
  const auto look = session_->look();
  const auto most = [&](const std::vector<Id>& pictures) {
    std::map<Id, int> count;
    for (const Id id : pictures)
      if (const auto stop = look->stops.find(session_->stopOf(id)); stop != look->stops.end()) ++count[stop->second.divisionId];
    const auto it = std::max_element(count.begin(), count.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return it != count.end() ? it->first : 0;
  };
  std::vector<Id> marks, all;
  for (const auto& t : marked())
    if (t.kind == Thing::Kind::Picture) marks.push_back(t.id);
  if (const Id one = most(marks); one != 0) return one;
  if (const auto page = look->displayPages.find(this->page()); page != look->displayPages.end())
    for (const auto& in : page->second.instances) all.push_back(in.instanceId);
  return most(all);
}

std::optional<Id> Editor::knobLike() const {
  const auto fits = [&](Id id) {
    if (session_->stopOf(id) == 0 || artOf(id)) return false;
    // The name stands beside the picture, not in it.
    const auto name = plainName(session_->nameOf(id));
    const auto texts = session_->textsOf(id);
    return !name.empty() && std::any_of(texts.begin(), texts.end(), [&](Id t) { return plainName(session_->text(t)->text) == name; });
  };
  for (const auto& t : marked())
    if (t.kind == Thing::Kind::Picture && fits(t.id)) return t.id;
  const auto look = session_->look();
  const auto page = look->displayPages.find(this->page());
  if (page == look->displayPages.end()) return std::nullopt;
  std::map<Id, std::vector<Id>> alike;
  for (const auto& in : page->second.instances)
    if (session_->stopOf(in.instanceId) != 0) alike[in.imageSetId].push_back(in.instanceId);
  std::vector<const std::vector<Id>*> order;
  for (const auto& [image, all] : alike) order.push_back(&all);
  std::stable_sort(order.begin(), order.end(), [](const auto* a, const auto* b) { return a->size() > b->size(); });
  for (size_t i = 0; i < std::min<size_t>(order.size(), 12); ++i)
    for (size_t k = 0; k < std::min<size_t>(order[i]->size(), 3); ++k)
      if (fits((*order[i])[k])) return (*order[i])[k];
  return std::nullopt;
}

std::vector<juce::Point<int>> Editor::spots(int count, juce::Rectangle<int> cell, Id division) const {
  Ground on;
  on.page = window_.consoleView().artworkBounds();
  const auto look = session_->look();
  std::vector<juce::Rectangle<int>> near;
  for (const auto& t : marked())
    if (const auto b = layer_.boundsOf(t); t.kind == Thing::Kind::Picture && !b.isEmpty()) near.push_back(b);
  const bool chosen = !near.empty();
  std::optional<juce::Rectangle<int>> title;
  if (const auto page = look->displayPages.find(this->page()); page != look->displayPages.end()) {
    for (const auto& in : page->second.instances) {
      const auto b = layer_.boundsOf({Thing::Kind::Picture, in.instanceId});
      if (b.isEmpty()) continue;
      if (session_->switchOf(in.instanceId) == 0 && session_->controlOf(in.instanceId) == 0) {
        if (5 * b.getWidth() < 4 * on.page.getWidth() || 5 * b.getHeight() < 4 * on.page.getHeight()) on.pictures.push_back(b);
        continue;
      }
      on.taken.push_back(b);
      const auto stop = look->stops.find(session_->stopOf(in.instanceId));
      if (stop == look->stops.end()) continue;
      on.knobs.push_back(b);
      if (!chosen && stop->second.divisionId == division) near.push_back(b);
    }
    const auto d = look->divisions.find(division);
    for (const auto& t : page->second.texts) {
      const auto b = layer_.boundsOf({Thing::Kind::Text, t.textInstanceId});
      if (b.isEmpty()) continue;
      on.taken.push_back(b);
      if (d != look->divisions.end() && plainName(t.text) == plainName(d->second.name)) title = b;
    }
  }
  for (const auto& [id, k] : look->keyboards)
    if (const auto b = layer_.boundsOf({Thing::Kind::Keyboard, id}); !b.isEmpty()) on.taken.push_back(b);
  const juce::Point<int> size(cell.getWidth(), cell.getHeight());
  if (near.empty() && title)
    if (const auto first = underTitle(*title, size, on)) near.push_back(*first);
  std::vector<juce::Point<int>> out;
  for (const auto& r : freePlaces(count, size, std::move(near), on)) out.push_back(r.getPosition() - cell.getPosition());
  return out;
}

const RecipeGround& Editor::groundOf(Id division) {
  const auto [it, fresh] = grounds_.try_emplace(division);
  if (fresh)
    if (const auto* own = proc_.extension()) {
      juce::MouseCursor::showWaitCursor();
      it->second = own->groundIn(proc_, division);
      juce::MouseCursor::hideWaitCursor();
    }
  return it->second;
}

NewStop Editor::stopFor(const Pick& pick, Id division) {
  const auto& shelf = shelves_[static_cast<size_t>(pick.shelf)];
  const auto& stop = shelf.stops[static_cast<size_t>(pick.stop)];
  NewStop out{stop.name, division, stop.ranks};
  const auto keys = session_->keysOf(division);
  for (auto& part : out.ranks) {
    if (part.firstKey && !part.keys) {
      part.firstKey = std::clamp(*part.firstKey, keys.lowest, keys.lowest + keys.count - 1);
      part.keys = keys.lowest + keys.count - *part.firstKey;
    }
    if (part.made.recipe.empty() || shelf.kind != Shelf::Kind::Ready) continue;
    const auto& ground = groundOf(division);
    if (ground.gainDb != 0.0) part.made.gain = ground.gainDb;
    for (const auto& [key, value] : ground.keys) part.made.recipe.emplace(key, value);
  }
  return out;
}

void Editor::takeRoom(EditSession& s, Id division) {
  const auto& e = s.edits();
  if (e.reverbSeconds || e.reverbWidth || std::none_of(e.ranks.begin(), e.ranks.end(), [](const auto& r) { return !r.second.recipe.empty(); })) return;
  const auto& ground = groundOf(division);
  if (!ground.reverbSeconds && !ground.width) return;
  s.change("Church", [&](OrganEdits& now) {
    now.reverbSeconds = ground.reverbSeconds;
    now.reverbWidth = ground.width;
  });
}

void Editor::addStops(const std::vector<Pick>& picks, Id division) {
  if (!isOn() || picks.empty()) return;
  const auto like = knobLike();
  const auto box = like ? layer_.boundsOf({Thing::Kind::Picture, *like}) : juce::Rectangle<int>();
  const auto picture = like ? pictureOf(*like) : EditSession::Picture();
  Art art;
  art.style = "ivory";
  art.width = art.height = box.isEmpty() ? knobSize() : 0;
  // With the name that stands beside it.
  auto cell = box.isEmpty() ? juce::Rectangle<int>(art.width, art.height) : box;
  if (like)
    for (const Id t : session_->textsOf(*like))
      if (plainName(session_->text(t)->text) == plainName(session_->nameOf(*like)))
        if (const auto b = layer_.boundsOf({Thing::Kind::Text, t}); !b.isEmpty()) cell = cell.getUnion(b);
  const auto places = spots(static_cast<int>(picks.size()), cell - box.getPosition(), division);
  std::vector<Thing> made;
  edit([&](EditSession& s) {
    s.together([&] {
      for (size_t i = 0; i < picks.size(); ++i) {
        const NewStop stop = stopFor(picks[i], division);
        Id id = 0;
        if (!box.isEmpty()) {
          const auto whole = layer_.wholeFor({Thing::Kind::Picture, *like}, box.withPosition(places[i]));
          id = s.addStop(stop, page(), refOf(EditKind::Image, picture.image), whole.getX(), whole.getY(), picture.on, picture.off, *like);
        } else {
          id = addKnob(s, library_, stop, page(), art, places[i]);
        }
        const auto knobs = s.knobsOf(id);
        if (!knobs.empty()) made.push_back({Thing::Kind::Picture, knobs.front()});
      }
      takeRoom(s, division);
    });
  });
  layer_.mark(std::move(made));
}

int Editor::knobSize() const {
  // As the others here are, or a fair part of the page.
  std::vector<int> sizes;
  const auto look = session_->look();
  if (const auto page = look->displayPages.find(this->page()); page != look->displayPages.end())
    for (const auto& in : page->second.instances)
      if (session_->stopOf(in.instanceId) != 0)
        if (const auto b = layer_.boundsOf({Thing::Kind::Picture, in.instanceId}); !b.isEmpty()) sizes.push_back(std::max(b.getWidth(), b.getHeight()));
  if (!sizes.empty()) {
    std::nth_element(sizes.begin(), sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() / 2), sizes.end());
    return std::clamp(sizes[sizes.size() / 2], 24, 300);
  }
  const auto art = window_.consoleView().artworkBounds();
  return std::clamp(std::min(art.getWidth() / 12, art.getHeight() / 8), 40, 160);
}

void Editor::addRanks(const std::vector<Pick>& picks) {
  const auto things = marked();
  const Id stop = isOn() && things.size() == 1 && things[0].kind == Thing::Kind::Picture ? session_->stopOf(things[0].id) : 0;
  pane_.chose();
  if (stop == 0 || picks.empty()) return;
  const Id division = session_->look()->stops.at(stop).divisionId;
  edit([&](EditSession& s) {
    s.together([&] {
      for (const auto& pick : picks)
        for (const auto& part : stopFor(pick, division).ranks) s.addPart(stop, part);
      takeRoom(s, division);
    });
  });
}

std::vector<Id> Editor::markedStops() const {
  std::vector<Id> out;
  for (const auto& t : marked())
    if (t.kind == Thing::Kind::Picture && kindOf(t) == Kind::Stop) out.push_back(t.id);
  // Knobs that stand side by side are one row, though not to the pixel.
  const auto box = [this](Id id) { return layer_.boundsOf({Thing::Kind::Picture, id}); };
  std::sort(out.begin(), out.end(), [&](Id a, Id b) { return box(a).getY() < box(b).getY(); });
  for (auto from = out.begin(); from != out.end();) {
    const auto first = box(*from);
    const auto to = std::find_if(from, out.end(), [&](Id id) { return box(id).getY() >= first.getCentreY(); });
    std::sort(from, to, [&](Id a, Id b) { return box(a).getX() < box(b).getX(); });
    from = to;
  }
  return out;
}

std::vector<Id> Editor::stopsInHand() const {
  std::vector<Id> out;
  for (const Id knob : markedStops())
    if (const Id stop = session_->stopOf(knob); std::find(out.begin(), out.end(), stop) == out.end()) out.push_back(stop);
  return out;
}

void Editor::chooseStops(const std::vector<Pick>& picks) {
  if (!isOn()) return;
  const auto knobs = markedStops();
  pane_.chose();
  if (knobs.empty() || picks.empty()) return;
  edit([&](EditSession& s) {
    s.together([&] {
      for (size_t i = 0; i < std::min(knobs.size(), picks.size()); ++i) {
        const Id stop = s.stopOf(knobs[i]);
        const Id division = s.look()->stops.at(stop).divisionId;
        const NewStop with = stopFor(picks[i], division);
        s.setParts(stop, with.ranks);
        s.renameStop(stop, with.name);
        takeRoom(s, division);
      }
    });
  });
}

std::vector<Editor::Guest> Editor::guests() const {
  std::vector<Guest> out;
  const auto& e = session_->edits();
  const auto look = session_->look();
  for (const auto& [n, s] : e.stops) {
    const Id id = s.base != 0 ? s.base : editId(EditKind::Stop, n);
    const auto stop = look->stops.find(id);
    if (stop == look->stops.end()) continue;
    for (const auto& r : s.ranks) {
      const auto rank = r.rank.added ? e.ranks.find(r.rank.n) : e.ranks.end();
      if (rank == e.ranks.end() || rank->second.source == 0) continue;
      const auto on = proc_.organModel().ranks.find(editId(EditKind::Rank, r.rank.n));
      if (on != proc_.organModel().ranks.end() && !on->second.generated) out.push_back({r.rank.n, rank->second.source, id, stop->second.divisionId});
    }
  }
  return out;
}

bool Editor::canMatch() const {
  if (proc_.extension() == nullptr || session_ == nullptr) return false;
  const auto stops = stopsInHand();
  const auto all = guests();
  return std::any_of(all.begin(), all.end(), [&](const Guest& g) { return std::find(stops.begin(), stops.end(), g.stop) != stops.end(); });
}

void Editor::match() {
  if (!canMatch()) return;
  const auto stops = stopsInHand();
  auto all = guests();
  std::erase_if(all, [&](const Guest& g) { return std::find(stops.begin(), stops.end(), g.stop) == stops.end(); });
  match(all);
}

void Editor::match(const std::vector<Guest>& guests) {
  const auto* ear = proc_.extension();
  if (!isOn() || ear == nullptr || guests.empty()) return;
  // The stops of one organ stay as loud beside each other as they were.
  std::map<std::pair<int, Id>, std::set<Id>> from;
  std::set<Id> all;
  for (const auto& g : guests) {
    const Id rank = editId(EditKind::Rank, g.rank);
    all.insert(rank);
    from[{g.source, g.division}].insert(rank);
  }
  juce::MouseCursor::showWaitCursor();
  edit([&](EditSession& s) {
    s.change("Match", [&](OrganEdits& e) {
      for (const auto& [where, ranks] : from) {
        const auto here = ear->soundBeside(proc_, all, where.second), there = ear->soundOf(proc_, ranks);
        if (here.pipes < 3 || there.pipes == 0) continue;
        // A recording can be made to end sooner, never to ring longer. Half a
        // second is what stops without a church have.
        double faster = 0.0;
        if (const double own = here.seconds > 0.0 ? here.seconds : 0.5; here.releases > 0 && there.seconds > 1.1 * own) faster = 60.0 / own - 60.0 / there.seconds;
        for (const Id id : ranks) {
          auto& r = e.ranks.at(editNumber(EditKind::Rank, id));
          const double gain = std::clamp(std::round(2.0 * (r.gain.value_or(0.0) + here.levelDb - there.levelDb)) / 2.0, -40.0, 20.0);
          r.gain = gain != 0.0 ? std::optional<double>(gain) : std::nullopt;
          r.releaseDecay = faster > 0.0 ? std::optional<double>(std::min(240.0, std::round(10.0 * faster) / 10.0)) : std::nullopt;
        }
      }
    });
  });
  juce::MouseCursor::hideWaitCursor();
}

double Editor::churchOf(Id rank) {
  const auto* ear = proc_.extension();
  const auto& ranks = proc_.organModel().ranks;
  if (const auto it = ranks.find(rank); ear == nullptr || it == ranks.end() || it->second.generated) return 0.0;
  const auto [it, fresh] = churches_.try_emplace(rank);
  if (fresh) it->second = ear->soundOf(proc_, {rank}).seconds;
  return it->second;
}

void Editor::addPanel(int ready, Id division) {
  if (!isOn() || ready >= static_cast<int>(panels_.size())) return;
  const auto art = console().artworkBounds();
  const int w = std::max(400, art.getWidth()), h = std::max(300, art.getHeight());
  const ReadyPanel* panel = ready >= 0 ? &panels_[static_cast<size_t>(ready)] : nullptr;
  const auto of = session_->look()->divisions.find(division);
  const std::string name = panel != nullptr ? panel->name : of != session_->look()->divisions.end() ? of->second.name : TRANS("Panel").toStdString();
  // The shelves are the panels, one after another.
  Pick first;
  for (int i = 0, before = -1; panel != nullptr && i <= ready; ++i) {
    if (before < 0 || panels_[static_cast<size_t>(i)].organ != panels_[static_cast<size_t>(before)].organ) first = {before < 0 ? 1 : first.shelf + 1, 0};
    else first.stop += static_cast<int>(panels_[static_cast<size_t>(before)].stops.size());
    before = i;
  }
  const int head = h / 9;
  Id made = 0;
  edit([&](EditSession& s) {
    s.together([&] {
      made = s.addPage(name, w, h);
      Art wood;
      wood.style = "wood1";
      EditRef image;
      s.change("New picture", [&](OrganEdits& e) { image = EditSession::imageIn(e, library_.image(wood)); });
      const Thing back = s.addPicture(made, image, 0, 0, w, h, true);
      s.element(back.id, "Layer", [](OrganEdits::Element& el) { el.layer = 0; });
      const Thing title = s.addText(made, name, 0, head / 4);
      s.label(title.id, "Title", [&](OrganEdits::Label& l) {
        l.at[0].width = w;
        l.at[0].height = head;
        l.font = "Georgia";
        l.size = head / 2;
        l.colour = 0xf2e6cf;
        l.across = l.down = 3;
      });
      if (panel == nullptr) return;
      const int count = static_cast<int>(panel->stops.size());
      const auto rows = inRows(count, {w / 20, head + head / 2, w - w / 10, h - 2 * head}, std::min(w / 10, h / 6));
      Art knob;
      knob.style = "ivory";
      knob.width = knob.height = rows.size;
      for (int i = 0; i < count; ++i) addKnob(s, library_, stopFor({first.shelf, first.stop + i}, division), made, knob, rows.at[static_cast<size_t>(i)]);
      takeRoom(s, division);
    });
  });
  layer_.mark({});
  pane_.chose();
  window_.showConsolePageOf(made);
}

void Editor::addMenu(juce::PopupMenu& m) const {
  m.addItem(23, TRANS("Organ stop"));
  m.addItem(24, TRANS("Panel"));
  m.addItem(20, TRANS("Text"));
  m.addItem(22, TRANS("Picture"));
  m.addItem(21, TRANS("Page"));
}

bool Editor::added(int item) {
  if (item == 20) return addText(), true;
  if (item == 21) return addPage(), true;
  if (item == 22) return addPicture(), true;
  if (item == 23) return pane_.choose(Chooser::What::Stop), true;
  if (item == 24) return pane_.choose(Chooser::What::Panel), true;
  return false;
}

void Editor::setPlaying(bool playing) {
  // The test note takes every key.
  if (playing) listen(false);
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
  if (style.what == Library::For::Plain) {
    // It fills the place there is.
    if (const auto box = layer_.boundsOf({Thing::Kind::Picture, instance}); style.sized && !box.isEmpty()) {
      a.width = std::clamp(box.getWidth(), 8, 2000);
      a.height = std::clamp(box.getHeight(), 8, 2000);
    }
    return a;
  }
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
  if (style.lettered) a.name = session_->nameOf(instance);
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
      if (!style->sized) {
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
