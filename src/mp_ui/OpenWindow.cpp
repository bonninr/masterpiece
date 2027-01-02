#include "OpenWindow.h"
#include "CalloutGrip.h"

#include "InstallWindow.h"
#include "LockUi.h"
#include "Mobile.h"
#include "Styles.h"
#include "TextRoom.h"

#include <algorithm>
#include <map>

namespace mp::ui {

namespace {
constexpr int kRowH = kMobile ? 56 : 46;
const juce::Colour kBg(0xff15171c), kRowBg(0xff20232a), kRowHover(0xff2a2f3a),
    kText(0xffe6e8ec), kDim(0xff8c93a0);

// "GrandOrgue" or "Hauptwerk", from the file: two favourites with one name are
// usually the same organ in both formats.
juce::String formatOf(const juce::File& f) {
  const auto ext = f.getFileExtension().toLowerCase();
  if (ext == ".organ" || ext == ".orgue") return "GrandOrgue";
  if (ext == ".disposition") return "jOrgan";
  if (ext.endsWith("hauptwerk_xml")) return "Hauptwerk";
  if (ext == ".rar" || ext.endsWith("_hauptwerk_rar")) return TRANS("package");
  return {};
}
}  // namespace

// One favourite: its name and file, opened by a touch anywhere on it.
class OpenPanel::Row : public juce::Component, public juce::SettableTooltipClient, public LongPressHolder {
public:
  Row(OpenPanel& owner, int slot, juce::String name, juce::String detail, bool canUp, bool canDown)
      : owner_(owner), slot_(slot), name_(std::move(name)), detail_(std::move(detail)) {
    for (auto* b : {&up_, &down_}) {
      addAndMakeVisible(*b);
      b->setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    up_.setEnabled(canUp);
    down_.setEnabled(canDown);
    // An ArrowButton paints the same enabled or not, so a dead arrow is dimmed.
    up_.setAlpha(canUp ? 1.0f : 0.3f);
    down_.setAlpha(canDown ? 1.0f : 0.3f);
    up_.setTooltip(TRANS("Move up the list"));
    down_.setTooltip(TRANS("Move down the list"));
    up_.onClick = [this] { owner_.move(slot_, -1); };
    down_.onClick = [this] { owner_.move(slot_, +1); };
    addChildComponent(settings_);
    settings_.setVisible(owner_.settings_ != nullptr);
    settings_.setTooltip(TRANS("Choose what to load before the organ loads"));
    settings_.onClick = [this] {
      // The row can be gone by the time the code is typed.
      const auto open = [safe = juce::Component::SafePointer<OpenPanel>(&owner_), slot = slot_] {
        if (safe != nullptr) safe->openSlot(slot, true);
      };
      if (!settingsHeld(owner_.proc_, open)) open();
    };
    addAndMakeVisible(rename_);
    rename_.onClick = [this] { owner_.rename(slot_); };
    addAndMakeVisible(remove_);
    remove_.onClick = [this] {
      owner_.proc_.favourites().organs.clear(slot_);
      owner_.proc_.saveFavourites();
      owner_.refresh();
    };
    // An installed organ is not a favourite: it has no place in the list to
    // move, and no name of the player's to change.
    if (slot_ < 0)
      for (juce::Component* c : {static_cast<juce::Component*>(&up_), static_cast<juce::Component*>(&down_),
                                 static_cast<juce::Component*>(&rename_), static_cast<juce::Component*>(&remove_)})
        c->setVisible(false);
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
    setTitle(name_);
  }

  void paint(juce::Graphics& g) override {
    auto r = getLocalBounds().toFloat().reduced(0.0f, 2.0f);
    g.setColour(tone(isMouseOver(true) ? kRowHover : kRowBg));
    g.fillRoundedRectangle(r, 6.0f);
    auto text = getLocalBounds().reduced(12, 4).withTrimmedRight(textRight_);
    g.setColour(tone(kDim));
    g.setFont(juce::Font(juce::FontOptions(13.0f)));
    if (slot_ > 0) g.drawText(juce::String(slot_), text.removeFromLeft(26), juce::Justification::centredLeft);
    auto top = text.removeFromTop(text.getHeight() / 2 + 2);
    g.setColour(tone(kText));
    g.setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)));
    g.drawText(name_, top, juce::Justification::bottomLeft, true);
    g.setColour(tone(kDim));
    g.setFont(juce::Font(juce::FontOptions(12.0f)));
    g.drawText(detail_, text, juce::Justification::topLeft, true);
  }

  void resized() override {
    auto r = getLocalBounds().reduced(6, 8);
    const int b = kMobile ? 40 : 30;
    // A phone held upright leaves the arrows out: a row is dragged there.
    const bool narrow = getWidth() < 460;
    const int w = narrow ? 66 : kMobile ? 86 : 74;
    if (slot_ >= 0) {
      remove_.setBounds(r.removeFromRight(w));
      r.removeFromRight(4);
      rename_.setBounds(r.removeFromRight(w));
      r.removeFromRight(4);
    }
    if (settings_.isVisible()) settings_.setBounds(r.removeFromRight(w));
    if (slot_ >= 0) {
      up_.setVisible(!narrow);
      down_.setVisible(!narrow);
      if (!narrow) {
        r.removeFromRight(8);
        down_.setBounds(r.removeFromRight(b).reduced(4));
        up_.setBounds(r.removeFromRight(b).reduced(4));
      }
    }
    textRight_ = getWidth() - r.getRight();
  }

  int slot() const { return slot_; }
  void mouseEnter(const juce::MouseEvent&) override { repaint(); }
  void mouseExit(const juce::MouseEvent&) override { repaint(); }
  void mouseDown(const juce::MouseEvent& e) override {
    // A finger scrolls a list longer than its window. Held still for half a
    // second, it takes the row along.
    if (!fingerScrolls(e) || !owner_.canDrag()) return;
    hold_.onHeld = [this] { pickUp(true); };
    hold_.begin(e.getPosition(), this);
  }
  void mouseUp(const juce::MouseEvent& e) override {
    hold_.end();
    if (dragging_) {
      pickUp(false);
      owner_.dropRow(slot_, e.getEventRelativeTo(getParentComponent()).y);
    } else if (!e.mods.isPopupMenu() && !owner_.scroll_->moved(e) && getLocalBounds().contains(e.getPosition())) {
      // A press released on its own row is a click (#1047), however long it
      // was held. A touchpad click moves the pointer a few pixels on the
      // way, and a row that asked for a still pointer opened only now and
      // then.
      owner_.openSlot(slot_);
    }
  }
  void mouseDrag(const juce::MouseEvent& e) override {
    hold_.moved(e.getPosition());
    // A reorder begins once the pointer has gone a quarter of a row up or
    // down, well past the wander of a click.
    if (!dragging_ && !fingerScrolls(e) && std::abs(e.getDistanceFromDragStartY()) >= kRowH / 4 && owner_.canDrag())
      pickUp(true);
    if (dragging_) owner_.dragRow(*this, e.getEventRelativeTo(getParentComponent()).y);
  }
  LongPress& longPress() override { return hold_; }

private:
  void pickUp(bool on) {
    dragging_ = on;
    setViewportIgnoreDragFlag(on);  // the list stands still meanwhile
    if (on) toFront(false);
  }
  LongPress hold_;
  OpenPanel& owner_;
  int slot_;
  juce::String name_, detail_;
  int textRight_ = 0;
  bool dragging_ = false;
  juce::ArrowButton up_{"Up", 0.75f, kDim}, down_{"Down", 0.25f, kDim};
  juce::TextButton settings_{TRANS("Settings")}, rename_{TRANS("Rename")}, remove_{TRANS("Remove")};
};

OpenPanel::OpenPanel(MasterpieceProcessor& p, std::function<void(const juce::File&)> open,
                     std::function<void()> browse, std::function<void(const juce::File&)> settings)
    : proc_(p), open_(std::move(open)), browse_(std::move(browse)), settings_(std::move(settings)) {
  // The list as the program and every plugin left it (#1486).
  proc_.refreshFavourites();
  addAndMakeVisible(search_);
  search_.setTextToShowWhenEmpty(TRANS("Search the favourites"), kDim);
  search_.setColour(juce::TextEditor::backgroundColourId, kRowBg);
  setStyledColour(search_, juce::TextEditor::textColourId, kText);
  search_.setColour(juce::TextEditor::outlineColourId, juce::Colour(0xff3a404c));
  search_.setFont(juce::Font(juce::FontOptions(15.0f)));
  search_.setIndents(10, 6);
  search_.onTextChange = [this] { refresh(); };
  // Return opens the first organ the search shows.
  search_.onReturnKey = [this] {
    if (!rowViews_.empty()) openSlot(rowViews_.front()->slot());
  };
  search_.onEscapeKey = [this] { close(); };

  addAndMakeVisible(sort_);
  sort_.addItem(TRANS("Slot order"), 1);
  sort_.addItem(TRANS("Last used"), 2);
  sort_.addItem(TRANS("Most used"), 3);
  sort_.addSeparator();
  sort_.addItem(TRANS("Installed"), kInstalled);
  sort_.setSelectedId(static_cast<int>(proc_.favouriteSort()) + 1, juce::dontSendNotification);
  sort_.onChange = [this] {
    if (!showsInstalled()) proc_.setFavouriteSort(static_cast<FavouriteSort>(sort_.getSelectedId() - 1));
    refresh();
  };

  addAndMakeVisible(viewport_);
  viewport_.setViewedComponent(&rows_, false);
  viewport_.setScrollBarsShown(true, false);
  viewport_.setScrollBarThickness(CalloutGrip::kScrollBar);

  addChildComponent(empty_);
  empty_.setJustificationType(juce::Justification::centred);
  empty_.setColour(juce::Label::textColourId, kDim);

  addAndMakeVisible(status_);
  status_.setColour(juce::Label::textColourId, kDim);

  addAndMakeVisible(addCurrent_);
  addCurrent_.setTooltip(TRANS("Keep the organ now on the console in this list"));
  addCurrent_.onClick = [this] {
    const int slot = proc_.addCurrentOrganToFavourites();
    status_.setText(slot == 0 ? TRANS("All 64 slots are taken")
                              : TRANS("Added on slot %1").replace("%1", juce::String(slot)),
                    juce::dontSendNotification);
    refresh();
  };
  addAndMakeVisible(another_);
  another_.setTooltip(TRANS("Any organ on this computer, in the file dialog"));
  another_.onClick = [this] {
    // After the window has closed (#1259): a file dialog started while the
    // Open window was still closing was dismissed with it on Windows, and
    // with an organ loaded this window always comes first.
    auto browse = browse_;
    close();
    juce::MessageManager::callAsync([browse] {
      if (browse) browse();
    });
  };
  // Installing and uninstalling, from the Installed list (#1024).
  addChildComponent(install_);
  install_.setTooltip(TRANS("Install an organ's packages into the organs folder"));
  install_.onClick = [this] {
    auto open = open_;
    auto& proc = proc_;
    close();
    InstallPanel::showInstall(proc, open);
  };
  addChildComponent(uninstall_);
  uninstall_.setTooltip(TRANS("Remove an organ's packages from the organs folder"));
  uninstall_.onClick = [this] {
    if (settingsHeld(proc_)) return;
    auto open = open_;
    auto& proc = proc_;
    close();
    InstallPanel::showUninstall(proc, open);
  };
  setSize(kMobile ? 720 : 680, 520);
  // No favourite yet, and organs installed: the window opens on them.
  if (proc_.favourites().organs.used().empty() && !proc_.installedOrgans().isEmpty())
    sort_.setSelectedId(kInstalled, juce::dontSendNotification);
  refresh();
  // A favourite saved or removed in another instance shows while the window
  // is open.
  startTimer(1000);
}

OpenPanel::~OpenPanel() = default;

void OpenPanel::timerCallback() {
  // Not while a row is held: it is inside what a refresh rebuilds.
  if (juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) return;
  if (proc_.refreshFavourites() && !showsInstalled()) refresh();
}

void OpenPanel::refresh() {
  rowViews_.clear();
  const bool installed = showsInstalled();
  addCurrent_.setVisible(!installed);
  install_.setVisible(installed && !kMobile);
  uninstall_.setVisible(installed && !kMobile);
  search_.setTextToShowWhenEmpty(installed ? TRANS("Search the installed organs") : TRANS("Search the favourites"),
                                 kDim);
  search_.repaint();  // JUCE leaves the old words on the screen
  if (installed) {
    installed_ = proc_.installedOrgans();
    const auto query = search_.getText().trim().toLowerCase();
    int y = 0;
    for (int i = 0; i < installed_.size(); ++i) {
      const juce::File& f = installed_.getReference(i);
      const auto name = MasterpieceProcessor::organTitle(f);
      if (query.isNotEmpty() && !name.toLowerCase().contains(query)) continue;
      // Played from its RAR packages: where the RAR is, not the folder
      // Masterpiece unpacked it into (#1259).
      const juce::File archive = MasterpieceProcessor::packagedArchiveOf(f);
      juce::String detail = archive != juce::File() ? archive.getFullPathName()
                                                    : f.getParentDirectory().getParentDirectory().getFullPathName();
      if (const auto kind = formatOf(f); kind.isNotEmpty()) detail = kind + ": " + detail;
      auto row = std::make_unique<Row>(*this, -(i + 1), name, detail, false, false);
      row->setTooltip(name + "\n" + (archive != juce::File() ? archive : f).getFullPathName());
      rows_.addAndMakeVisible(*row);
      row->setBounds(0, y, 10, kRowH);
      y += kRowH;
      rowViews_.push_back(std::move(row));
    }
    empty_.setVisible(rowViews_.empty());
    empty_.setText(installed_.isEmpty()
                       ? TRANS("No organ installed yet. Install one from its package.")
                       : TRANS("No installed organ matches \"%1\".").replace("%1", search_.getText().trim()),
                   juce::dontSendNotification);
    resized();
    return;
  }
  const auto& bank = proc_.favourites().organs;
  const auto slots = bank.ordered(proc_.favouriteSort());
  const auto query = search_.getText().trim().toLowerCase();
  std::map<std::string, int> named;
  for (int s : slots) ++named[bank.at(s).name];
  int y = 0;
  for (size_t i = 0; i < slots.size(); ++i) {
    const int slot = slots[i];
    const auto& fav = bank.at(slot);
    const juce::File f(juce::String::fromUTF8(fav.target.c_str()));
    const juce::String name = juce::String::fromUTF8(fav.name.c_str());
    if (query.isNotEmpty() && !name.toLowerCase().contains(query) &&
        !f.getFileName().toLowerCase().contains(query))
      continue;
    juce::String detail = f.getFileName();
    if (named[fav.name] > 1)
      if (const auto kind = formatOf(f); kind.isNotEmpty()) detail = kind + ": " + detail;
    if (!f.existsAsFile() && !MasterpieceProcessor::portableCopyFor(f).existsAsFile())
      detail = TRANS("not found: %1").replace("%1", f.getFullPathName());
    // Moving is by place in the whole list, so it is offered only unfiltered
    // and in slot order.
    const bool canMove = canDrag();
    auto row = std::make_unique<Row>(*this, slot, name, detail, canMove && i > 0,
                                     canMove && i + 1 < slots.size());
    // A long name is cut where the row ends; the whole of it, and which file
    // it is, under the pointer (#1836).
    row->setTooltip(name + "\n" + f.getFullPathName());
    rows_.addAndMakeVisible(*row);
    row->setBounds(0, y, 10, kRowH);
    y += kRowH;
    rowViews_.push_back(std::move(row));
  }
  empty_.setVisible(rowViews_.empty());
  empty_.setText(slots.empty() ? TRANS("No favourite organs yet. Open one, then add it here.")
                               : TRANS("No favourite matches \"%1\".").replace("%1", search_.getText().trim()),
                 juce::dontSendNotification);
  const auto loaded = proc_.loadedOrganFile();
  addCurrent_.setEnabled(loaded != juce::File() &&
                         bank.slotOf(loaded.getFullPathName().toStdString()) == 0);
  resized();
}

void OpenPanel::openSlot(int slot, bool settingsFirst) {
  if (slot < 0) {
    const int i = -slot - 1;
    if (i >= installed_.size()) return;
    const juce::File f = installed_[i];
    auto open = settingsFirst ? settings_ : open_;
    close();
    if (open) open(f);
    return;
  }
  const juce::File f(juce::String::fromUTF8(proc_.favourites().organs.at(slot).target.c_str()));
  if (!f.existsAsFile() && !MasterpieceProcessor::portableCopyFor(f).existsAsFile()) {
    // A set on a drive not plugged in: said, and the favourite kept.
    status_.setText(TRANS("Not found: %1").replace("%1", f.getFullPathName()), juce::dontSendNotification);
    return;
  }
  auto open = settingsFirst ? settings_ : open_;
  close();
  if (open) open(f);
}

void OpenPanel::move(int slot, int by) {
  auto& bank = proc_.favourites().organs;
  const auto slots = bank.used();
  const auto at = std::find(slots.begin(), slots.end(), slot);
  if (at == slots.end()) return;
  const auto i = static_cast<long>(at - slots.begin()) + by;
  if (i < 0 || i >= static_cast<long>(slots.size())) return;
  // The two swap slots, so the gaps a player left stay where they are.
  const int other = slots[static_cast<size_t>(i)];
  const Favourite a = bank.at(slot), b = bank.at(other);
  bank.set(slot, b);
  bank.set(other, a);
  proc_.saveFavourites();
  status_.setText(TRANS("%1 is on slot %2")
                      .replace("%1", juce::String::fromUTF8(a.name.c_str()))
                      .replace("%2", juce::String(other)),
                  juce::dontSendNotification);
  refresh();
}

bool OpenPanel::canDrag() const {
  return search_.getText().trim().isEmpty() && proc_.favouriteSort() == FavouriteSort::Slot;
}

void OpenPanel::dragRow(Row& row, int y) {
  row.setTopLeftPosition(0, juce::jlimit(0, rows_.getHeight() - kRowH, y - kRowH / 2));
}

void OpenPanel::dropRow(int slot, int y) {
  auto& bank = proc_.favourites().organs;
  if (bank.moveToPlace(slot, y / kRowH)) proc_.saveFavourites();
  // Posted: the row that asked is inside what is being rebuilt.
  juce::Component::SafePointer<OpenPanel> self(this);
  juce::MessageManager::callAsync([self] {
    if (self != nullptr) self->refresh();
  });
}

void OpenPanel::rename(int slot) {
  const auto& fav = proc_.favourites().organs.at(slot);
  auto* w = new juce::AlertWindow(TRANS("Rename"), TRANS("The name this favourite shows."),
                                  juce::MessageBoxIconType::NoIcon);
  w->addTextEditor("name", juce::String::fromUTF8(fav.name.c_str()));
  w->addButton(TRANS("OK"), 1, juce::KeyPress(juce::KeyPress::returnKey));
  w->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  juce::Component::SafePointer<OpenPanel> self(this);
  w->enterModalState(true, juce::ModalCallbackFunction::create([self, w, slot](int r) {
                       if (self == nullptr || r != 1) return;
                       const auto name = w->getTextEditorContents("name").trim();
                       if (name.isEmpty()) return;
                       auto& bank = self->proc_.favourites().organs;
                       auto f = bank.at(slot);
                       f.name = name.toStdString();
                       bank.set(slot, f);
                       self->proc_.saveFavourites();
                       self->refresh();
                     }),
                     true);
}

void OpenPanel::close() {
  // Posted: the button that asked is inside what is being closed.
  juce::Component::SafePointer<juce::DialogWindow> dw(findParentComponentOfClass<juce::DialogWindow>());
  juce::MessageManager::callAsync([dw] {
    if (dw != nullptr) dw->closeButtonPressed();
  });
}

void OpenPanel::visibilityChanged() {
  // Typing finds an organ at once on a computer; on a phone or tablet the
  // keyboard would cover the list before it was asked for.
  if (isShowing() && !kMobile) search_.grabKeyboardFocus();
}

void OpenPanel::paint(juce::Graphics& g) { g.fillAll(tone(kBg)); }

void OpenPanel::resized() {
  auto r = getLocalBounds().reduced(14);
  auto top = r.removeFromTop(kMobile ? 44 : 34);
  sort_.setBounds(top.removeFromRight(roomFor(sort_, 130, top.getHeight())));
  top.removeFromRight(8);
  search_.setBounds(top);
  r.removeFromTop(10);
  auto bottom = r.removeFromBottom(kMobile ? 44 : 34);
  another_.setBounds(bottom.removeFromRight(200));
  bottom.removeFromRight(8);
  addCurrent_.setBounds(bottom.removeFromRight(210));
  install_.setBounds(addCurrent_.getBounds());
  bottom.removeFromRight(8);
  uninstall_.setBounds(bottom.removeFromRight(160));
  r.removeFromBottom(6);
  status_.setBounds(r.removeFromBottom(22));
  r.removeFromBottom(4);
  viewport_.setBounds(r);
  empty_.setBounds(r);
  const int w = juce::jmax(0, r.getWidth() - 12);
  rows_.setSize(w, static_cast<int>(rowViews_.size()) * kRowH);
  for (auto& row : rowViews_) row->setSize(w, kRowH);
}

void OpenPanel::show(MasterpieceProcessor& p, std::function<void(const juce::File&)> open,
                     std::function<void()> browse, std::function<void(const juce::File&)> settings) {
  // With an organ on the console the window opens even with no favourite,
  // for its "Add the organ now loaded" (#519).
  p.refreshFavourites();
  if (p.favourites().organs.used().empty() && p.loadedOrganFile() == juce::File() &&
      p.installedOrgans().isEmpty()) {
    if (browse) browse();
    return;
  }
  juce::DialogWindow::LaunchOptions o;
  auto panel = std::make_unique<OpenPanel>(p, std::move(open), std::move(browse), std::move(settings));
  o.content.setOwned(panel.release());
  o.dialogTitle = TRANS("Open");
  o.dialogBackgroundColour = kBg;
  o.escapeKeyTriggersCloseButton = true;
  o.useNativeTitleBar = true;
  o.resizable = true;
  launchDialog(o, true, &p);
}

}  // namespace mp::ui
