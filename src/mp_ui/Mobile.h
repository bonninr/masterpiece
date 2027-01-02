#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <set>

namespace mp::ui {

// Phones and tablets. One window at a time, filling the screen, worked by a
// finger rather than a mouse: a dialog sized for a desktop opened beside the
// console instead, at its desktop size, with a title bar too thin to touch.
#if JUCE_ANDROID || JUCE_IOS
inline constexpr bool kMobile = true;
#else
inline constexpr bool kMobile = false;
#endif

// Whether the automatic setup is offered: on computers and iPads. On Android
// and on an iPhone it would run for many minutes on a small, warm processor,
// and its numbers would not hold for long.
inline bool automaticSetupOffered() {
#if JUCE_ANDROID
  return false;
#elif JUCE_IOS
  return juce::SystemStats::getDeviceDescription().containsIgnoreCase("iPad");
#else
  return true;
#endif
}

// Whether presses are worked as a finger's in every window: on phones and
// tablets, and elsewhere with MASTERPIECE_TOUCH=1. Otherwise each window and
// panel has its own Touch screen setting. A touch screen on Linux can send
// the presses of a mouse, so the setting decides and the kind of press does not.
bool touchInput();
// The main window's Touch screen setting: the stop list and the Combinations
// window follow it. True wherever touchInput() is.
void setMainTouch(bool on);
bool mainTouch();

// A touch screen has no right button, and Android reports a mouse's as the
// left one (#474): a finger held still for half a second opens what a
// right-click opens. begin() on the press, moved() on each drag, end() on
// the release; onHeld runs once the finger has stayed put long enough.
class LongPress : private juce::Timer {
public:
  static constexpr int kMs = 500;
  std::function<void()> onHeld;
  // `host`, when given, shows a ring under the finger for the second half of
  // the wait: the menu is about to open.
  void begin(juce::Point<int> at, juce::Component* host = nullptr) {
    at_ = at;
    held_ = false;
    host_ = host;
    from_ = onScreen(at);
    ringShown_ = false;
    startTimer(kMs / 2);
  }
  // A finger that moves is sliding or scrolling. True while it is still
  // where it pressed: on the screen, as a page that scrolls takes `host` along.
  bool moved(juce::Point<int> to) {
    if (isTimerRunning() && onScreen(to).getDistanceFrom(from_) > 8) end();
    return isTimerRunning();
  }
  void end() {
    stopTimer();
    hideRing();
  }
  // The press became a long press: its release does nothing else.
  bool held() const { return held_; }
  bool waiting() const { return isTimerRunning(); }
  // Whether the ring shows, for a test.
  bool ringShown() const { return ring_ != nullptr && ring_->isVisible(); }
  juce::Point<int> where() const { return at_; }
  // What the timer does, for a test.
  void fire() {
    stopTimer();
    hideRing();
    held_ = true;
    if (onHeld) onHeld();
  }
  // The first half of the wait over, for a test.
  void halfway() {
    ringShown_ = true;
    showRing();
  }

private:
  // A ring that closes in on the finger.
  struct Ring : juce::Component, private juce::Timer {
    Ring() {
      setInterceptsMouseClicks(false, false);
      startTimerHz(60);
    }
    void paint(juce::Graphics& g) override {
      const float t = juce::jlimit(0.0f, 1.0f, static_cast<float>(juce::Time::getMillisecondCounter() - start) /
                                                   static_cast<float>(kMs / 2));
      auto r = getLocalBounds().toFloat().reduced(2.0f);
      g.setColour(juce::Colours::white.withAlpha(0.35f));
      g.drawEllipse(r, 3.0f);
      juce::Path arc;
      arc.addCentredArc(r.getCentreX(), r.getCentreY(), r.getWidth() / 2, r.getHeight() / 2, 0.0f, 0.0f,
                        juce::MathConstants<float>::twoPi * t, true);
      g.setColour(juce::Colour(0xff4aa8d8));
      g.strokePath(arc, juce::PathStrokeType(3.0f));
    }
    void timerCallback() override { repaint(); }
    uint32_t start = juce::Time::getMillisecondCounter();
  };
  void timerCallback() override {
    if (!ringShown_) {
      halfway();
      startTimer(kMs - kMs / 2);
      return;
    }
    fire();
  }
  juce::Point<int> onScreen(juce::Point<int> p) const { return host_ != nullptr ? host_->localPointToGlobal(p) : p; }
  void showRing() {
    if (host_ == nullptr) return;
    ring_ = std::make_unique<Ring>();
    constexpr int kSize = 44;
    ring_->setBounds(at_.x - kSize / 2, at_.y - kSize / 2, kSize, kSize);
    host_->addAndMakeVisible(*ring_);
  }
  void hideRing() {
    if (ring_ != nullptr && ring_->getParentComponent() != nullptr) ring_->getParentComponent()->removeChildComponent(ring_.get());
    ring_.reset();
  }
  juce::Point<int> at_, from_;
  bool held_ = false;
  bool ringShown_ = false;
  juce::Component::SafePointer<juce::Component> host_;
  std::unique_ptr<Ring> ring_;
};

// Which of several on the screen: the mouse 0, the fingers 1 and up, a pen
// 1000. Down: pressed still, as far as the system has told.
inline int fingerOf(const juce::MouseInputSource& s) {
  return s.isTouch() ? 1 + s.getIndex() : s.getType() == juce::MouseInputSource::InputSourceType::pen ? 1000 : 0;
}
inline int fingerOf(const juce::MouseEvent& e) { return fingerOf(e.source); }
bool fingerDown(int finger);

// For what one finger works at a time: the first one down has it until it
// lifts, and another, or the same one reported twice, does nothing.
class OneFinger {
public:
  bool down(const juce::MouseEvent& e) {
    if (finger_ >= 0 && !has(e) && fingerDown(finger_)) return false;
    finger_ = fingerOf(e);
    return true;
  }
  bool has(const juce::MouseEvent& e) const { return finger_ == fingerOf(e); }
  bool up(const juce::MouseEvent& e) {
    if (!has(e)) return false;
    finger_ = -1;
    return true;
  }

private:
  int finger_ = -1;
};

// A finger on a page longer than its window: it moves the page.
bool fingerScrolls(const juce::MouseEvent& e);

// A page that scrolls takes along what the finger pressed, which then lies
// under the finger as it lifts: JUCE clicked that button, and the stop of a
// panel or the organ in a list was chosen. While one of these exists, a finger
// that moved its page clicks no button, in any window. What is no button asks
// moved().
class FingerScroll : private juce::MouseListener {
public:
  FingerScroll() { juce::Desktop::getInstance().addGlobalMouseListener(this); }
  ~FingerScroll() override { juce::Desktop::getInstance().removeGlobalMouseListener(this); }
  bool moved(const juce::MouseEvent& e) const { return fingers_.count(fingerOf(e)) != 0 || movesPage(e); }

private:
  static bool movesPage(const juce::MouseEvent& e);
  void mouseDown(const juce::MouseEvent& e) override { fingers_.erase(fingerOf(e)); }
  void mouseDrag(const juce::MouseEvent& e) override;
  std::set<int> fingers_;  // those that moved a page since they went down
};

// A component with a long press of its own, for a test to fire.
struct LongPressHolder {
  virtual ~LongPressHolder() = default;
  virtual LongPress& longPress() = 0;
};

// The part of the screen an app may draw in: the whole display less the
// system's own bars.
juce::Rectangle<int> screenArea();

// The whole screen the app has, the bars included: where a full-screen
// window goes, with its content placed in screenArea().
juce::Rectangle<int> screenBounds();

// Opens a panel in a box that points at `area`, in screen coordinates. A panel
// too big for the screen scrolls in it. `owner`, as launchDialog's.
void popUp(std::unique_ptr<juce::Component> panel, juce::Rectangle<int> area, const void* owner);

#if JUCE_IOS
// The window scene's bounds now and its safe part, from UIKit (IosAccess.mm).
// False before the app has a scene.
bool sceneBounds(juce::Rectangle<int>& whole, juce::Rectangle<int>& safe);
// The scenes' windows, one per line, for the log (IosAccess.mm).
juce::String describeWindows();
#endif

// On a phone or tablet, makes a window fill the screen, with a title bar
// tall enough to touch and its close button in reach. Does nothing elsewhere.
void fitToScreen(juce::DocumentWindow& window);
// A window put back where it was saved, kept wholly on the display it lands
// on: moved inside that display's usable area, and made smaller when it is
// larger. A window saved on a big screen came back on a small one partly off
// its edge, and the left of every console page was out of sight.
void keepOnScreen(juce::Component& window);
// Whether windows reopen where they were left, the player's View setting; the
// editor sets it from the processor. Off, they open centred at their size.
bool rememberWindowPlaces();
void setRememberWindowPlaces(bool on);
// Shows a window built hidden and already placed, at that place. On X11 a
// move before showing is only a request to the window manager, which can map
// the window where it was made (the top left) and move it after; the window
// is made afresh first, so it is created where it belongs.
void showInPlace(juce::TopLevelWindow& window);

// Shows or hides a window that floats over the console (combinations,
// recorder), above every other window while `onTop`. On Linux the window is
// made afresh each time it opens, with `onTop` fixed until it closes: X11
// takes "above" only when a window is created, so JUCE changes it on an open
// window by destroying and remaking it, and a window manager forgets it while
// the window is hidden (#140: on top the first time, not after reopening, and
// a window remade on every change of focus caught clicks where it had been).
void showFloating(juce::DocumentWindow& window, bool show, bool onTop);
// macOS: the system's full screen and View > Full screen are one (#1429).
// Whether the console takes the system's state `now`: the same at the check
// before, so not a window on its way in or out, different from the
// console's, and no change the program asked for still settling.
inline bool followsSystemFullScreen(bool now, bool before, bool console, bool settling) {
  return !settling && now == before && now != console;
}

// Linux: full screen is the window over the whole display, and the desktop
// can end it by itself, from GNOME's overview or by moving the window
// (#1674). The console leaves full screen when the window has covered the
// display and two checks in a row find it smaller or elsewhere. A desktop
// that keeps a panel of its own never lets the window cover the display, and
// there the console stays as the player set it.
class FullScreenCover {
public:
  // At every check. True when the console should leave full screen.
  bool ended(bool consoleFull, bool covers) {
    if (!consoleFull) {
      covered_ = false;
      misses_ = 0;
      return false;
    }
    if (covers) {
      covered_ = true;
      misses_ = 0;
      return false;
    }
    return covered_ && ++misses_ >= 2;
  }

private:
  bool covered_ = false;
  int misses_ = 0;
};

// Whether a window covers a display, to the pixel or two that a scale factor
// rounds away.
inline bool coversDisplay(juce::Rectangle<int> window, juce::Rectangle<int> display) {
  return window.expanded(2).contains(display);
}

// Every window showFloating showed, and any other marked kFollowsFront, above
// the console while this program is in front and not above anyone else's
// windows when it is not (#1427): the split, the learning windows and the
// console profiles were left above other programs. `except` keeps a rule of
// its own (the combinations window). The main window's timer calls it.
void followFront(bool front, const juce::Component* except = nullptr);
inline const juce::Identifier kFollowsFront{"mpFollowsFront"};

// Whether those windows belong above the others now: while this program is in
// front, and no panel of a sound driver is open inside it.
bool floatsNow();
// Called before a sound driver opens its own panel (ASIO). The panel is an
// ordinary window inside the program, and came up behind the Settings window:
// the windows above the others step down first. They stay down until one of
// the program's own windows has the focus back.
void stepDownForDriverPanel();

// The rule behind both, apart from any window. `focused` is the program's own
// window that has the focus, or null.
class DriverPanel {
public:
  void opens(const void* focused) {
    from_ = focused;
    state_ = State::Opening;
  }
  bool isOpen(const void* focused) {
    if (state_ == State::Opening && focused != from_) state_ = focused == nullptr ? State::Open : State::Closed;
    else if (state_ == State::Open && focused != nullptr) state_ = State::Closed;
    return state_ != State::Closed;
  }

private:
  enum class State { Closed, Opening, Open };
  State state_ = State::Closed;
  const void* from_ = nullptr;
};

// On a phone or tablet every panel and dialog is shown inside the main window,
// in this layer over the console: one window for the system to place, turn
// and give touches to. Separate windows each needed their own size, safe area
// and place in front, and a hidden one still took every touch on iOS (#197).
// Menus and alerts keep windows of their own: they are made and destroyed,
// never left hidden, and a menu inside the main window lost its items from
// the accessibility tree. Set by the main window on a phone or tablet.
void setPanelHost(juce::Component* host);
juce::Component* panelHost();

// Whether a shown window's "above" may follow the program in and out of the
// front. Not on Linux; see showFloating.
#if JUCE_LINUX
constexpr bool kLiveOnTop = false;
#else
constexpr bool kLiveOnTop = true;
#endif

// DialogWindow::LaunchOptions::launchAsync, with the dialog fitted to the
// screen on a phone or tablet. Every dialog opens through here. A dialog that
// names nothing to centre on, opened while a window kept above the others is
// active, is centred on the main window (setDialogCentre).
//
// A dialog opened with `modal` false leaves the console in reach: it floats
// above the program's other windows, as the Combinations window does, and is
// deleted when it closes (#1091). On Linux the desktop keeps it over the main
// window. Phones and tablets show every dialog the same way.
//
// `owner` is the processor the dialog shows. A dialog can outlive a plug-in's
// window, and it goes with the plug-in (closeWindowsOf).
juce::DialogWindow* launchDialog(juce::DialogWindow::LaunchOptions& options, bool modal = true,
                                 const void* owner = nullptr);
// A window of the program opens where the player last left it, and at that
// size when it is resizable; the place is written down as it hides or goes
// (#1723). `kind` names the window, the same in every language.
void keepWindowPlace(juce::ResizableWindow& window, const juce::String& kind);
// The size a player added to a call-out panel, such as Rank routing, kept
// between openings (#1723).
juce::Point<int> savedCalloutExtra(const juce::String& kind);
void saveCalloutExtra(const juce::String& kind, juce::Point<int> extra);
// Closes the dialogs of `owner` opened with `modal` false, and those of
// nobody. They show the organ that is loaded, so a load closes them first
// (`forLoad`).
void closeModelessDialogs(bool forLoad, const void* owner);
// Closes the panels of `owner` opened through popUp, at once: they write to
// the window they point at as they close, a note's text for one.
void closeCallOutsOf(const void* owner);
// Closes those and every dialog of `owner`, which goes next.
void closeWindowsOf(const void* owner);
// While either closes them for a load or for good: a window that would ask,
// as it closes, to load the organ again asks nothing.
bool closingForLoad();
// The size a resizable dialog opens at: the size it was last left at, never
// smaller than its own, and no larger than `screen` when that is not empty.
juce::Rectangle<int> reopenedDialogSize(juce::Rectangle<int> saved, juce::Rectangle<int> own,
                                        juce::Rectangle<int> screen);
// Whether a window reopens at `place`, where it was last left: enough of its
// title bar on one of `screens` to grab it, and at least half of it on that
// screen. Any other place -- a screen unplugged, the resolution lowered --
// opens centred.
bool dialogPlaceUsable(juce::Rectangle<int> place, const juce::Array<juce::Rectangle<int>>& screens);
// `place` moved whole onto the screen it overlaps most, with room above it
// for the title bar: a place kept at 100 % text size and reopened at 150 %
// ran off the right and the bottom.
juce::Rectangle<int> keptOnScreen(juce::Rectangle<int> place, const juce::Array<juce::Rectangle<int>>& screens);
// The main window, set by it: dialogs open in its middle, wherever the
// Recorder or another window of the program is.
void setDialogCentre(juce::Component* main);
juce::Component* dialogCentre();
// What a dialog naming nothing is centred on, with `active` the program's
// active window: the main window, or null for JUCE's own choice, the active one.
juce::Component* dialogCentreFor(const juce::TopLevelWindow* active);

// The tooltips of the main window and the windows beside it. JUCE raises a
// modal dialog over any other window brought to the front, a tooltip's too,
// so a tip shown on the desktop came up behind the dialog it belonged to.
// launchDialog gives each dialog tooltips of its own, drawn inside it, and
// these leave that dialog's controls to them.
class DesktopTooltips : public juce::TooltipWindow {
public:
  DesktopTooltips() : juce::TooltipWindow(nullptr, 700) {}
  juce::String getTipFor(juce::Component& component) override;
  // The size of the window the tip belongs to (#1432). JUCE takes it from the
  // component under the mouse, transforms and all: over the console, a page
  // drawn at a third of its size, the tip came out a third of its size and,
  // placed by the same factor, far from the pointer.
  float getDesktopScaleFactor() const override;

private:
  juce::Component::SafePointer<juce::Component> window_;
};

// Gives a dialog's content tooltips of its own, which go with it.
void giveOwnTooltips(juce::Component& content);
// Whether a component's tips are shown by a dialog's own tooltips.
bool inOwnTooltips(const juce::Component& component);

// macOS: an open or save panel hides while another program is in front, and
// comes back with this one (#492; MacWindows.mm). The application calls it
// once at startup; a plug-in leaves the host's panels alone. Nothing elsewhere.
#if JUCE_MAC
void keepFileDialogsWithProgram();
#else
inline void keepFileDialogsWithProgram() {}
#endif

// macOS: the system's thermal state ("nominal", "fair", "serious",
// "critical"), for the performance check. Empty elsewhere.
#if JUCE_MAC
juce::String macThermalState();
#else
inline juce::String macThermalState() { return {}; }
#endif

// Closes the front-most window other than `mainWindow`, as its own close
// button would: Android's back button. False when there was none, so the
// system's own back behaviour applies. A window whose properties set
// kStaysOpen is never closed this way.
bool closeFrontWindow(juce::Component* mainWindow);
inline const juce::Identifier kStaysOpen{"mpStaysOpen"};

// A menu that a click outside closes without the click doing anything else
// (#1247). JUCE closes a menu at once on a click outside it and lets the
// click through to what lies under it, unless the click lands on the
// component the menu is attached to. Attached to its window, at the same
// place, a click anywhere in the window only closes the menu.
juce::PopupMenu::Options closingClickStays(juce::PopupMenu::Options o);
// menu.showMenuAsync, with closingClickStays.
void showMenu(juce::PopupMenu& menu, const juce::PopupMenu::Options& o, std::function<void(int)> done = nullptr);

// Whether a file name is something a phone or tablet opens: a .rar or .orgue
// package. Always true on a desktop, which opens loose definitions too.
bool isMobilePackage(const juce::String& fileName);

// Where organs brought onto a phone or tablet are kept: the app's own
// storage, which the loader can read by path.
juce::File importedOrgansFolder();

// Android hands a chosen file over as a document, not a path, and the loader
// reads paths (the archive reader seeks through a package). A document in
// the device's own storage is read where it is, through a descriptor the
// system opens for it; `done` receives a path that reads it, and nothing is
// copied. Otherwise (a cloud drive streams, and cannot seek) the document is
// copied into importedOrgansFolder() first, with a progress window and a
// Cancel button, and `done` receives the copy; or nothing, if it was
// cancelled or failed. A copy already there with the same name and size is
// reused rather than copied again.
void importDocument(const juce::URL& document, std::function<void(juce::File)> done);

// Makes again, at startup, the paths of documents read in place in earlier
// sessions, so the last organ and the favourites reopen. Before any organ is
// loaded; does nothing on the desktop.
void restoreLinkedDocuments();

// The filter for a chooser that opens a file whose type Android may not know.
// Android's chooser goes by type, and refuses a .musicxml or a .scl beside an
// .xml, and a .mid saved with no ending. There it offers every file; what is
// picked is read before it is used.
inline juce::String openFilter(const char* wildcards) {
 #if JUCE_ANDROID
  juce::ignoreUnused(wildcards);
  return "*";
 #else
  return wildcards;
 #endif
}

// The file or folder a chooser gave back. On iPhone and iPad it is lent
// through a security-scoped URL, and the loan is started and held as for an
// organ: read by its plain path after the chooser closed, a picked impulse
// response was refused and nothing was said (#197).
//
// Android gives a document, not a path: it is copied into the "Picked" folder
// of Masterpiece's own data, and the copy is what comes back. A folder comes
// back as nothing there.
juce::File pickedFile(const juce::FileChooser& chooser);

// Writes to the place a save chooser gave back. `write` is handed a path with
// `extension` (".mid"). On Android that path is a file of Masterpiece's own,
// sent to the document afterwards. False when nothing was written; true for a
// cancelled chooser, which has nothing to say. `saved`: the path written, or
// nothing on Android.
bool savePicked(const juce::FileChooser& chooser, const juce::String& extension,
                const std::function<bool(const juce::File&)>& write, juce::File* saved = nullptr);

// The file a chosen name stands for. The ending goes after the whole name:
// "St. Anne" has a point in it and no ending. The chooser asked about a file
// of the name given, so one that has this name already is kept, and the new
// one is numbered.
juce::File withEnding(const juce::File& chosen, const juce::String& extension);

// What the two above do with a document. `name`: what the copy is called.
// Another file of that name in the folder is left alone.
juce::File copyOfDocument(const juce::URL& document, const juce::String& name, const juce::File& folder);
bool writeToDocument(const juce::URL& document, const juce::String& extension,
                     const std::function<bool(const juce::File&)>& write);

#if JUCE_IOS
// iPhone and iPad lend a picked document or folder through a security-scoped
// URL (#197). Starts that access from the bookmark the file chooser keeps in
// `picked`, holds it until the program ends, and remembers it for the next
// start; returns the path to read it by, or nothing when the loan failed.
// Nothing is copied: a package is read where it is. See IosAccess.mm.
juce::File holdPickedAccess(const juce::URL& picked);
// Lends again, at startup, what was picked in earlier sessions.
void restoreHeldAccess();
// The paths of what is remembered as lent, for the checks in the Log tab.
juce::StringArray heldDocuments();
// One line per remembered document for those checks: its path and how its
// loan went at this start (bookmark resolved, renewed, access started).
juce::StringArray heldDocumentReport();
// Where a remembered path is now. The system may give a lent document another
// path at a later start: the app's own folder after it is installed again, a
// file the player moved. The path itself when nothing moved.
juce::File heldLocation(const juce::File& remembered);
#endif

// `path` after the file or folder it lies in moved: each move is the old path
// and the new one. The path itself when no move holds it.
juce::String movedPath(const juce::String& path,
                       const std::vector<std::pair<juce::String, juce::String>>& moves);

}  // namespace mp::ui
