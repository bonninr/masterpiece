// The playable console.
//
// This is the working console, not the final one: a stop jamb grouped by
// division, expression shoes, a keyboard you can play with the mouse, and a
// load button. The full HW-parity console (DisplayPage/ImageSet artwork,
// alternate layouts, Touch Menu, MIDI learn) is M3/M4 and is specified in
// docs/screens/ — this exists so the organ can be played and heard now, which
// is what tells us whether the engine is right.
#pragma once
#include <array>

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "../mp_audio/MasterpieceProcessor.h"
#include "AccessibleToggle.h"
#include "Mobile.h"
#include "CombinationsWindow.h"
#include "CouplersWindow.h"
#include "LearnInTurnWindow.h"
#include "ConsoleProfileWindow.h"
#include "SplitKeyboardWindow.h"
#include "TunerWindow.h"
#include "StatisticsWindow.h"
#include "MidiMonitorWindow.h"
#include "VirtualDisplaysWindow.h"
#include "ControllersWindow.h"
#include "PerformanceCheckWindow.h"
#include "TuningPanel.h"
#include "Console.h"
#include "LearnToast.h"
#include "PlayerBar.h"
#include "TopBarItems.h"
#include "PageWindow.h"
#include "Panels.h"
#if MP_HAS_SCORE
#include "ScorePanel.h"
#endif
#include "Icons.h"
#include "Mobile.h"
#include "StartScreen.h"
#include "UpdateCheck.h"

#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace mp::ui {

// The strip of keys at the bottom of the window. It plays the manual chosen
// beside it: on a channel that plays that manual for a message with no
// console, or where none does on the manual itself, as the keys drawn on the
// console do.
class KeyStrip final : public juce::MidiKeyboardComponent {
public:
  explicit KeyStrip(MasterpieceProcessor& p);
  // Called as often as wished: the player can change the channels.
  void play(Id keyboard);

  bool mouseDownOnKey(int note, const juce::MouseEvent& e) override;
  bool mouseDraggedToKey(int note, const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  bool keyPressed(const juce::KeyPress& key) override;
  bool keyStateChanged(bool isKeyDown) override;

private:
  // False when the key goes out on the channel.
  bool pressItself(int note, int finger);

  MasterpieceProcessor& proc_;
  Id itself_ = 0;               // the manual no channel reaches, else 0
  std::map<int, int> pressed_;  // on the manual itself: a finger's key
};

// One stop in the stop list: a tile a screen reader can read, whose state
// says whether the stop is drawn, and that the keyboard moves through.
//
// The tile carries the stop's own name; what a screen reader reads is the
// stop and the division it is in, "Principal 8, Great". The state is the
// stop's own: drawn or not.
class StopButton : public juce::TextButton, public AccessibleToggle {
public:
  explicit StopButton(const juce::String& text) : juce::TextButton(text) {}

  // What a screen reader reads: the stop's own name and the division it is
  // in.
  void setStopName(const juce::String& name, const juce::String& division);

  // Space and Enter draw and retire the stop, as a click does. The arrow
  // keys move through the list; the jamb tells the tile where the next stop
  // lies.
  bool keyPressed(const juce::KeyPress& key) override;
  std::function<void(StopButton&, const juce::KeyPress&)> onArrowKey;

  // A right-click opens the stop's MIDI menu and leaves the stop as it is.
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  std::function<void(StopButton&)> onMidiMenu;
  // A drag from this stop onto others: the jamb sets each one passed over.
  // True once the drag has left this stop and taken over from the click.
  std::function<bool(StopButton&, const juce::MouseEvent&)> onDragAcross;
  // That drag, for the jamb: when it began, the state it sets (1 drawn, 0
  // retired, -1 not yet off this stop), and the stop it is on. Kept here, as
  // two fingers each drag from a stop of their own.
  struct Drag {
    juce::Time began;
    int state = -1;
    StopButton* on = nullptr;
  } drag;

  // What the accessibility layer reads: the stop's name, and whether it is
  // drawn.
  juce::String accessibleName() const override { return accessibleName_; }
  bool accessibleDrawn() const override { return getToggleState(); }
  void accessibleToggle() override;

  // The handler the accessibility layer talks to. The component hands this
  // out when the stop is on screen, which needs a window; this asks for it
  // without one.
  std::unique_ptr<juce::AccessibilityHandler> makeAccessibilityHandler() {
    return createAccessibilityHandler();
  }

  // Touch: a finger held still opens the MIDI menu, for a test to fire.
  LongPress& longPress() { return longPress_; }

protected:
  std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
  juce::String accessibleName_;
  bool draggedAcross_ = false;
  LongPress longPress_;
};

// One division's stops, as a column of latching buttons. A stop whose ranks
// ship no pipes is drawn dimmed and cannot be drawn: demo sets are full of
// them, and a jamb that hides that is lying to the player.
class StopJamb : public juce::Component {
public:
  explicit StopJamb(MasterpieceProcessor& p);
  void rebuild();
  // Follow the engine: a stop drawn on the console, by a piston or from MIDI
  // shows here too. Called on the editor's timer.
  void refresh();
  // The height the grid needs at a given width: the columns follow the width.
  int heightFor(int width) const;
  // A stop's tile height, at the size chosen in View.
  int stopHeight() const;
  void resized() override;
  void paint(juce::Graphics& g) override;
  // Put the keyboard focus on the first stop: where a player who cannot see
  // the console starts reading the list.
  void focusFirstStop();
  // The stops in the order they are shown, for the keyboard and for the
  // tests.
  int stopCount() const { return static_cast<int>(entries_.size()); }
  StopButton* stopButtonAt(int index);

private:
  struct Entry {
    std::unique_ptr<StopButton> button;
    Id stopId = 0;
    // The switch a program coupler is. Zero for a stop.
    Id switchId = 0;
    Id divisionId = 0;
    bool playable = false;
    juce::String name;      // the stop's own name
    juce::String division;  // the division it is in
  };
  MasterpieceProcessor& proc_;
  std::vector<Entry> entries_;
  std::vector<std::unique_ptr<juce::Label>> headers_;
  // Move the keyboard focus from one stop to the next.
  void moveFocus(StopButton& from, const juce::KeyPress& key);
  // A drag across the list, from the stop it began on.
  bool dragAcross(StopButton& from, const juce::MouseEvent& e);
  juce::SharedResourcePointer<FingerScroll> scroll_;
};

// One shoe per enclosure, plus whatever else the organ exposes as a
// continuous control that an enclosure actually uses.
class ExpressionBar : public juce::Component {
public:
  explicit ExpressionBar(MasterpieceProcessor& p);
  void rebuild();
  void resized() override;

  // How many enclosures this organ actually has. An unenclosed organ should
  // not be offered a swell control at all, rather than an empty strip.
  int shoeCount() const { return static_cast<int>(shoes_.size()); }
  // Follow the engine: a pedal moved over MIDI moves its slider too.
  void refresh();

private:
  // A slider that offers MIDI learn on a right-click.
  class Shoe : public juce::Slider {
  public:
    Shoe(MasterpieceProcessor& p, Id controlId)
        : juce::Slider(juce::Slider::LinearVertical, juce::Slider::NoTextBox),
          proc_(p), controlId_(controlId) {}
    Id controlId() const { return controlId_; }
    void mouseDown(const juce::MouseEvent& e) override;

  private:
    MasterpieceProcessor& proc_;
    Id controlId_;
  };
  MasterpieceProcessor& proc_;
  std::vector<std::unique_ptr<Shoe>> shoes_;
  std::vector<std::unique_ptr<juce::Label>> labels_;
};

// The system's Bluetooth MIDI pairing window, one at a time. On macOS each
// press of the selector's "Bluetooth MIDI" button opened another window (#565).
// openPairingOnce calls `open` only while no pairing window is open; `open`
// hands the callback to the window, which calls it when the window closes.
bool openPairingOnce(const std::function<bool(juce::ModalComponentManager::Callback*)>& open);
// Points the selector's "Bluetooth MIDI" button at openPairingOnce. False
// where the selector has no such button (no Bluetooth MIDI on the platform).
bool guardPairingButton(juce::AudioDeviceSelectorComponent& selector);
// The pairing window through openPairingOnce, asking for the permission first
// where it is not yet given: the MIDI tab's "Bluetooth MIDI" button (#680).
void openBluetoothMidiPairing();

// The Audio and MIDI dialog: the device selector, and under it what belongs
// to the output rather than to any organ -- keeping portable speakers awake.
class AudioSettingsPanel : public juce::Component,
                           private juce::ChangeListener,
                           private juce::Timer {
public:
  AudioSettingsPanel(juce::AudioDeviceManager& devices, MasterpieceProcessor& p);
  ~AudioSettingsPanel() override;
  void resized() override;
  // The height the rows need, for the tab's scrolling.
  int contentHeight() const;

private:
  // The delay from a key to the speaker as the open device has it: the
  // selector shows one buffer's length, which is only part of it.
  void changeListenerCallback(juce::ChangeBroadcaster*) override;
  void showLatency();
  MasterpieceProcessor& proc_;
  juce::AudioDeviceManager& devices_;
  juce::AudioDeviceSelectorComponent selector_;
  juce::Label latency_;
  juce::TextButton autoSetup_{TRANS("Automatic setup")};
  std::unique_ptr<juce::DocumentWindow> autoWindow_;
  juce::ToggleButton keepAwake_{TRANS("Keep portable speakers awake")};
  juce::Slider level_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  // The master volume at each start (D#1774).
  juce::Label startVolumeLabel_;
  juce::Slider startVolume_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  // The peak limiter on the output: the switch, the ceiling it holds the
  // signal under and the rate the gain comes back at.
  juce::ToggleButton limiterOn_{TRANS("Output limiter")};
  juce::Label ceilingLabel_;
  juce::Slider ceiling_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::Label releaseLabel_;
  juce::Slider release_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  // Ready settings for the compressor and the limiter together.
  juce::Label presetLabel_;
  juce::ComboBox preset_;
  // The compressor ahead of the limiter: the switch, its five settings,
  // the detector's high-pass, and the reduction it is making now.
  juce::ToggleButton compressorOn_{TRANS("Output compressor")};
  juce::Label reduction_;
  struct Row {
    juce::Label label;
    juce::Slider slider{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  };
  Row threshold_, ratio_, attack_, compressorRelease_, makeup_;
  juce::Label highPassLabel_;
  juce::ComboBox highPass_;
  // The transfer curve beside the settings, with the level heard now on it.
  std::unique_ptr<juce::Component> curve_;
  void apply();
  // The limiter's two settings are only in use while it is on.
  void updateLimiterControls();
  void updateCompressorControls();
  // Every control from the processor, after a preset.
  void showSettings();
  // The menu names the preset the settings match, or none.
  void showPreset();
  void setUpRow(Row& row, const juce::String& name, double lo, double hi, double step,
                double value, const juce::String& suffix, const juce::String& tip,
                std::function<void(float)> set);
  void timerCallback() override;
};

// Organ name, load button, audio settings, and what the load actually found.
// A row of lamps per channel, lit up to the current level. Discrete segments
// rather than a continuous bar because the eye reads a count at a glance and
// has to measure a length; on an instrument whose loud registrations sit
// pinned near the top, "how many lamps" is the useful question.
class LevelMeter : public juce::Component, public juce::SettableTooltipClient, private juce::Timer {
public:
  explicit LevelMeter(MasterpieceProcessor& p);
  ~LevelMeter() override;
  void paint(juce::Graphics& g) override;
  // One look at the levels, as its timer takes ten times a second.
  void look();
  // The last lamp of a channel: over full scale in the last two seconds.
  bool over(int channel) const { return overTicks_[channel & 1] > 0; }

private:
  void timerCallback() override;
  MasterpieceProcessor& proc_;
  // What was last painted, so a still meter does not repaint 30 times a
  // second behind a console that is doing real work.
  int lit_[2] = {-1, -1};
  uint32_t oversSeen_[2] = {0, 0};
  int overTicks_[2] = {0, 0};  // looks left with the last lamp lit
  int darkTicks_ = 0;
};

class TopBar : public juce::Component {
public:
  using Callback = std::function<void()>;
  explicit TopBar(MasterpieceProcessor& p);
  void resized() override;
  // A small engraved line between the fader and the meter.
  void paint(juce::Graphics& g) override;
  void setStatus(const juce::String& text);
  // The status line lives along the bottom of the window, where it has the
  // whole width; the editor places it there.
  juce::Label& statusLabel() { return status_; }
  // The fader's width before the meter beside it gives way: its 58-pixel
  // readout and a track a hand can easily set a level on (#90).
  static constexpr int kFaderComfortWidth = 160;
  // The fader at its narrowest, once the meter has gone: the readout and a
  // shorter track. Only the narrowest windows come down to it, where the six
  // menus need the room to keep the band one row in every language; from a
  // little wider the fader is as wide as it was.
  static constexpr int kFaderMinWidth = 130;
  // The fader at its narrowest, with the bar's margins. Bypassing every
  // effect is set once, in Organ settings > Loading, and has no place here.
  static constexpr int kMinWidth = 8 + 6 + kFaderMinWidth;
  // The fader and the meter at their largest.
  static constexpr int kFullWidth = 8 + 6 + 320 + 8 + 112;

private:
  MasterpieceProcessor& proc_;
  LevelMeter meter_;
  // In decibels, because that is the only scale a volume control feels linear
  // on: the useful part of a 0..16 gain range is all crowded below 1.
  juce::Slider volume_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::Label status_;
};

// The band along the top of the window: the menus, the volume bar, the
// sequencer, the tuning button, save and panic. Worked out
// from the widths alone, so a test can lay it out in every language with no
// window.
constexpr int kTopBandHeight = 36;
// The temperament button: its text is the temperament and the pitch, "Equal
// 440", which a short name fits whole and a long one draws narrower.
constexpr int kTuningWidth = 110;
constexpr int kFrameWidth = 96;
// Around a menu's name: the button's 2 px margin and the text's own inset
// on each side, with a little air.
constexpr int kMenuPadding = 20;
// The widest a menu grows where the row has no room for every whole name. A
// longer one is drawn narrower to fit, and past that shortened with an
// ellipsis: the row holds whatever length a language gives a word.
constexpr int kMenuMaxWidth = 88;
// File, Organ, View, Settings, Window, Help.
constexpr size_t kMenuCount = 6;

struct TopBandLayout {
  std::array<juce::Rectangle<int>, kMenuCount> menus;  // File, Organ, View, Settings, Window, Help
  juce::Rectangle<int> bar;                   // the volume and the meter
  juce::Rectangle<int> setter, stepPrev, stepFrame, stepNext, tuning, save, panic;
  // Where each control asked for is, in the order asked; `bar`, `setter`
  // and the rest above are the same places by name, empty for one not asked.
  std::vector<juce::Rectangle<int>> items;
  bool stacked = false;  // the menus and the bar took a row of their own
};

// The width of a button's text, in the font it is drawn in at the band's
// height.
int textButtonTextWidth(juce::TextButton& b);

// Takes the band's row, or two rows on a narrow window, from the top of
// `area`. `menuText`: the menu names' widths, in the order of `menus`; below
// 0, the menu is in the Mac's own menu bar and takes no room.
// `items`: the controls after the menus, the standard bar's unless given.
// The volume takes the room left over; with a space in the bar it grows to
// its full size only, and the spaces share the rest.
TopBandLayout layoutTopBand(juce::Rectangle<int>& area, const std::array<int, kMenuCount>& menuText, bool mobile,
                            const std::vector<TopBarItem>* items = nullptr);

// The crescendo's step as the tuning button shows it under the temperament
// (#1724): the bare number, 0 at rest; empty on an organ with no crescendo
// (step below 0).
inline juce::String crescendoStepText(int step) { return step < 0 ? juce::String() : juce::String(step); }
// The tuning button's tip, which names the small figure when it shows
// (D#1754).
inline juce::String tuningTooltip(const juce::String& stepText) {
  return stepText.isEmpty()
             ? TRANS("Temperament, pitch and transposer for this organ")
             : TRANS("Temperament, pitch and transposer for this organ. The small figure is the crescendo "
                     "pedal's step, 0 when the pedal is closed.");
}

// The band's tuning button: what is in force, and the crescendo's step in
// small figures under it when the organ has a crescendo.
class TuningButton final : public juce::TextButton {
 public:
  void setStepText(const juce::String& t) {
    if (t == step_) return;
    step_ = t;
    repaint();
  }
  const juce::String& stepText() const { return step_; }
  void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

 private:
  juce::String step_;
};

// The width a page tab gives the icon that opens the page in a window of its
// own. A finger needs a wider target than a mouse: on phones and tablets the
// icon takes 44 pixels of the tab and is drawn at the same size as elsewhere.
inline int popOutIconWidth(bool touch) { return touch ? 44 : 16; }

// The page tabs, with a right-click that offers the page a window of its own.
class PageTabs : public juce::TabbedButtonBar {
public:
  PageTabs() : juce::TabbedButtonBar(juce::TabbedButtonBar::TabsAtTop) {}
  std::function<void(int)> onPopup;
  void popupMenuClickOnTab(int tabIndex, const juce::String&) override {
    if (onPopup) onPopup(tabIndex);
  }
};

class MasterpieceEditor : public juce::AudioProcessorEditor,
                          private juce::Timer,
                          private juce::ChangeListener,
                          private juce::KeyListener {
public:
  explicit MasterpieceEditor(MasterpieceProcessor& p);
  ~MasterpieceEditor() override;

  void paint(juce::Graphics& g) override;
  void resized() override;

  // Load an organ and refresh every panel from the new model. `graphicsOnly`
  // draws the console without reading any audio — see
  // MasterpieceProcessor::loadOrgan. `settingsFirst` opens Organ settings
  // before the samples are read, as an organ's first load does (#1802).
  void loadOrgan(const juce::File& odf, bool graphicsOnly = false, bool settingsFirst = false);
  // The same for an organ asked for from elsewhere, the web console or a file
  // opened in the system: a dialog open here closes first, as by its Cancel.
  void loadFromAfar(const juce::File& odf);
  // "Masterpiece 0.8.1 is out", at the right of the status bar for 30 s.
  void showUpdateNotice(const juce::String& latest);
  StartScreen& startScreen() { return startScreen_; }
  // The load itself, past the first-time settings.
  void startLoad(const juce::File& odf, bool graphicsOnly);
  // Ask for an organ file and load it. Shared with the first-run wizard.
  // `startIn` is where the chooser opens; empty is wherever it last was.
  void chooseAndLoadOrgan(const juce::File& startIn = {});
  // Open: the favourite organs first, then the file dialog (#250). With no
  // favourites it goes straight to the dialog.
  void showOpenMenu();
#if JUCE_IOS
  // A package that is one volume of a set: asks for the folder holding the
  // set, holds it, and opens the package again.
  void askForFolderOf(const juce::File& package, bool graphicsOnly, bool settingsFirst);
#endif
  // Show one of the organ's console pages, counting from 1. A set with jambs
  // on their own pages cannot be photographed from a script otherwise, and
  // this is also what --console-page drives.
  void showConsolePage(int oneBased);

private:
  // `playable`: the organ plays already and the rest of its samples come in.
  // The window then stands beside the console and takes no click from it.
  void showLoadingDialog(const juce::String& name);
  // The window a load ends in: the one that began it or, that one closed
  // since, the plugin's window opened in the middle of it. Null for none.
  static MasterpieceEditor* loadEndsIn(const juce::Component::SafePointer<MasterpieceEditor>& began,
                                       const MasterpieceProcessor& proc,
                                       const std::weak_ptr<std::atomic<bool>>& alive);
  // The message-thread half of a load, run once the loader thread is done.
  void finishLoad(const juce::File& odf, bool graphicsOnly,
                  const MasterpieceProcessor::LoadResult& result);
  // Its last part: the tabs, the panels, the manuals and the view.
  void takeInOrgan();
  void makeCombinations();
  // Non-owning: the dialog window owns itself once launched async, and this
  // is how it gets closed when the load ends. A close from the system
  // (Alt+F4) deletes it sooner, and this then reads null.
  juce::Component::SafePointer<juce::DialogWindow> loadWindow_;
  bool loading_ = false;
  bool joinsLoad_ = false;  // opened in the middle of a load: its window comes with the first tick
  // Run once the load in progress has finished: a first load reads the
  // organ without its audio, then asks for Organ settings, then loads.
  std::function<void()> afterLoad_;
  // Armed by checkPerformanceAfterLoad(): run at the next load with audio.
  bool perfCheckAfterLoad_ = false;
  void runFirstPerfCheck();
  std::unique_ptr<BenchCheckWindow> benchWindow_;

public:
  // The first-run wizard's check: once the next organ plays, the silent
  // performance check runs on the bench organ and applies the best setup.
  void checkPerformanceAfterLoad() { perfCheckAfterLoad_ = true; }
  // Fired once an organ is on screen, with its name. The host puts it in the
  // window title, which is the only load-progress signal visible from outside
  // the process — the status bar cannot be read, and a fixed wait is a guess
  // that a slow disk turns into a screenshot of a half-built console.
  std::function<void(const juce::String&)> onOrganLoaded;
  // Supplied by the application, which owns the device manager the settings
  // panel needs.
  std::function<void()> onSettings;
  // The organ's own settings: how it is loaded and which stops.
  std::function<void()> onOrganSettings;
  // Organ > a section: Organ settings, open on the tab of that name.
  std::function<void(const juce::String& tab)> onOrganSettingsTab;
  // After Panic has silenced the notes: the application opens the MIDI inputs
  // again, for a keyboard that stopped sending (#637).
  std::function<void()> onPanic;
  // Settings > a section: the settings window, open on the tab of that name.
  std::function<void(const juce::String& tab)> onSettingsTab;
  // View > Full screen: the application puts its window over the whole
  // display without its title bar, or back where it was. Unset, on a phone
  // or tablet and in a plug-in, the View menu does not offer it.
  std::function<void(bool on)> onFullScreen;
  // Set by the program on a desktop: the window to the taskbar.
  std::function<void()> onMinimise;
  // Full screen: the console alone. The menus and the top bar come over it
  // while the mouse is at the top edge, with a button to leave; Escape and
  // F11 leave too.
  void setFullScreen(bool on);
  // The window a View menu command acts on (#1431): of the detached page and
  // panel windows, the one in front, or nullptr for the main window.
  static juce::ResizableWindow* menuTarget(const std::vector<juce::ResizableWindow*>& detached,
                                           const juce::Component* active);
  juce::ResizableWindow* frontDetachedWindow() const;
  // Its panel, when that window is a panel's.
  PanelView* frontPanelView() const;
  bool fullScreen() const { return fullScreen_; }
  // For tests: the band brought over the console, or taken away, as the
  // mouse at the top edge does; and where the menus and the console are.
  void showFullScreenBandForTest(bool on) {
    fullScreenBand_ = on;
    resized();
  }
  juce::Rectangle<int> fileMenuBoundsForTest() const {
    return menuBar_ != nullptr ? menuBar_->getBounds() : fileMenu_.getBounds();
  }
  juce::MenuBarModel* menuBarForTest() { return menuModel_.get(); }
  // A menu taller than the room under its name opens over that name, and the
  // release of the same click then chooses the item under the mouse (#1840).
  // Splits it into columns that fit; returns how many.
  static int fitMenu(juce::PopupMenu& menu, int room, juce::LookAndFeel& look);
  // Puts the entries beyond the display mode under a last entry More, in the
  // menu at `index` of the bar; returns how many. Each keeps its number.
  static int foldMenu(juce::PopupMenu& menu, size_t index, DisplayMode mode);
  // What the update check says of the newest version, empty without an answer.
  static juce::String updateAnswer(const juce::String& latest);
  juce::Rectangle<int> updateNoticeBoundsForTest() const { return updateNotice_.getBounds(); }
  // For tests: a line for the player, and the line as the timer leaves it.
  void showAnswerForTest(const juce::String& text) { showAnswer(text); }
  void refreshForTest() { timerCallback(); }
  juce::String statusForTest() { return top_.statusLabel().getText(); }
  juce::Rectangle<int> menuBarBoundsForTest() const {
    return menuBar_ != nullptr ? menuBar_->getBounds() : juce::Rectangle<int>();
  }
  // Where the last menu's name ends in the bar.
  int menuBarNamesEndForTest() const {
    return menuBar_ != nullptr && menuBar_->getNumChildComponents() > 0
               ? menuBar_->getChildComponent(menuBar_->getNumChildComponents() - 1)->getRight()
               : 0;
  }
  bool menuButtonsShownForTest() const { return fileMenu_.isVisible(); }
  bool exitFullScreenShownForTest() const { return exitFullScreen_.isVisible(); }
  bool pressKeyForTest(const juce::KeyPress& key) { return keyPressed(key, this); }
  // For tests: the organ's panels read again, as a load does, and a
  // detached panel's window (null while it is a tab).
  void loadPanelsForTest() { loadPanels(); }
  // For tests: View > New panel, and how many panels there are.
  void addPanelForTest() { addPanel(); }
  void hidePanelTabForTest(int index) { setPanelTabHidden(index, true); }
  int panelCountForTest() const { return static_cast<int>(panels_.size()); }
  juce::DocumentWindow* panelWindowForTest(int index) const {
    return index >= 0 && index < static_cast<int>(panelWindows_.size())
               ? panelWindows_[static_cast<size_t>(index)].get()
               : nullptr;
  }
  juce::Rectangle<int> contentBoundsForTest() const {
    return consoleView_.isVisible() ? consoleView_.getBounds() : jambView_.getBounds();
  }
  // What the main window shows. A console page, a panel and the score each
  // have a tab; the stop list has none.
  struct MainView {
    enum class Kind { Console, StopList, Panel, Score };
    Kind kind = Kind::Console;
    int panel = -1;  // Kind::Panel: which panel
    bool operator==(const MainView& o) const { return kind == o.kind && panel == o.panel; }
  };
  // For tests: the organ loaded in the processor taken in, as the end of a
  // load does; the view; the tab strip; a tab pressed (a tab already the
  // current one sends no change, as with the mouse); a View menu item; and
  // what is drawn, read from the components: "console 0", "stop list",
  // "panel 0", "score".
  // One refresh of the readouts, as the timer does; where the frame readout is.
  void tickForTest() { timerCallback(); }
  juce::Rectangle<int> stepFrameBoundsForTest() const { return stepFrame_.getBoundsInParent(); }
  // The readout's two numbers as drawn, "level|place".
  juce::String tuningStepForTest() const { return tuningButton_.stepText(); }
  juce::String stepFrameNumbersForTest() const { return stepFrame_.levelNumber + "|" + stepFrame_.placeNumber; }
  void organLoadedForTest() {
    MasterpieceProcessor::LoadResult loaded;
    loaded.ok = true;
    finishLoad(proc_.loadedOrganFile(), true, loaded);
  }
  // The same with the load's own result, for a load that read its samples.
  void organLoadedForTest(const MasterpieceProcessor::LoadResult& loaded, bool graphicsOnly) {
    finishLoad(proc_.loadedOrganFile(), graphicsOnly, loaded);
  }
  // The window a load shows, as it opens; and the one there is now.
  void showLoadingForTest() { showLoadingDialog(proc_.loadedOrganFile().getFileName()); }
  juce::TextButton& cancelFillForTest() { return cancelFill_; }
  juce::DialogWindow* loadWindowForTest() const { return loadWindow_.getComponent(); }
  MainView viewForTest() const { return view_; }
  int currentTabForTest() const { return pageTabs_.getCurrentTabIndex(); }
  int tabCountForTest() const { return pageTabs_.getNumTabs(); }
  bool tabStripShownForTest() const { return pageTabs_.isVisible(); }
  void pressTabForTest(int tab) {
    if (tab == pageTabs_.getCurrentTabIndex()) return;
    pageTabs_.setCurrentTabIndex(tab, false);
    changeListenerCallback(&pageTabs_);
  }
  void chooseViewItemForTest(int id);
  juce::String drawnForTest() const;
  // Load the organ that is loaded now again, with whatever its settings say.
  void reloadOrgan();
  // The organ open in the processor, in a window made after it was loaded: a
  // plugin's window opened again. One still loading: the load, then the organ.
  void showOpenOrgan();
  // File > Import and Export, Organ > Copy settings (SettingsBackup.cpp): the
  // organ's settings or all of them to one file and back, and parts of another
  // organ's copied to this one.
  void exportSettings(bool all);
  void importSettings();
  void copySettingsFrom();
  void clearOrganSettings();
  // After settings were written behind the program's back: read them in.
  void adoptRestoredSettings(bool loadedOrganTouched, bool globalTouched);
  std::unique_ptr<juce::FileChooser> backupChooser_;
  // Ask whether the player holds the publisher's licence for this organ.
  void askForLicence();
  // The question itself; `answered` gets the player's answer.
  void askForPackage(const juce::String& package, const juce::String& name, const juce::File& start,
                     std::function<void(const juce::String&)> answered);
  std::unique_ptr<juce::FileChooser> packageChooser_;
  // The definition the console last drew: another one opens on its first
  // page, the same one reloaded stays on the page it shows (#1138).
  juce::File consoleOdf_;
  void askLicenceQuestion(const juce::String& organ, const juce::String& who,
                          std::function<void(bool)> answered);
  // Part of the set encrypted (#1775): load the rest, or stop.
  void askEncryptedQuestion(const juce::String& organ, int encrypted, int wanted, const juce::StringArray& ranks,
                            std::function<void(bool)> answered);
  // Several organs in one set of packages -- a perspective each, or full and
  // light: ask which, by name, the one opened last at the top.
  void chooseDefinition(const juce::Array<juce::File>& definitions, bool graphicsOnly, bool settingsFirst);
  // Asked before an organ's first load, or where the player asks for it, with the load to run afterwards.
  // Unset, the load simply starts.
  std::function<void(std::function<void()>)> onBeforeFirstLoad;

private:
  void timerCallback() override;
  void changeListenerCallback(juce::ChangeBroadcaster* source) override;
  // When the background cache save was first seen, and how far along it was:
  // the rate its time-left estimate is taken from.
  double cacheSaveStartMs_ = 0.0;
  double cacheSaveStartFraction_ = 0.0;
  // The last device note that reached no manual, as the status line says it.
  uint32_t unplayedSeen_ = 0;
  juce::String unplayedText_;
  juce::uint32 unplayedUntil_ = 0;
  juce::String powerText_;
  juce::uint32 powerUntil_ = 0;
  // A line for the player, in place of the live line until its time.
  juce::String answerText_;
  juce::uint32 answerUntil_ = 0;
  // The computer-keyboard shortcuts set in an object's MIDI window. Listened
  // for on the top-level window, so a key reaches them whatever has focus,
  // unless that thing uses the key itself.
  bool keyPressed(const juce::KeyPress& key, juce::Component* origin) override;
  void parentHierarchyChanged() override;
  juce::Component::SafePointer<juce::Component> keyWindow_;
  // A slider moved by the mouse wheel -- a touchpad's two-finger scroll --
  // takes the keyboard, as a click on it does, so the arrow keys go on
  // moving it rather than whatever had the keyboard before (#637). Listened
  // for on the desktop: every window's sliders, settings and console alike.
  struct WheelFocus final : juce::MouseListener {
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails&) override;
  } wheelFocus_;
  juce::SharedResourcePointer<FingerScroll> scroll_;

  bool fullScreen_ = false;
  bool fullScreenBand_ = false;   // the band over the console, the mouse at the top
  int fullScreenBandBottom_ = 0;  // where the band and the button under it end
  int fullScreenAway_ = 0;        // checks the mouse has been away from the band
  juce::TextButton exitFullScreen_{TRANS("Exit full screen")};
  // Behind the band over the console, so the menus do not sit on the artwork.
  struct BandBack final : juce::Component {
    void paint(juce::Graphics& g) override { g.fillAll(windowBackground()); }
  } fullScreenBack_;
  // Ten times a second while full screen: the mouse looked for at the top edge.
  struct FullScreenWatch final : juce::Timer {
    std::function<void()> tick;
    void timerCallback() override { tick(); }
  } fullScreenWatch_;
  void watchFullScreenMouse();

  MasterpieceProcessor& proc_;
  const bool openedInLoad_;  // the parts below may have been made with no organ
  TopBar top_;
  UpdateNotice updateNotice_{proc_};
  // Over the console of an organ whose load ended without its sound (#1844).
  StartScreen startScreen_{proc_};
  std::optional<StartScreen::Reason> silentBecause_;
  // At the left of the status line: the highest voice count and the late
  // blocks back to zero (#1370).
  juce::TextButton resetCounters_;
  juce::TextButton cancelFill_;
  ConsoleView console_;
  // A learn that took, shown briefly over the console (#1508).
  LearnToast learnToast_;
  uint32_t shownLearned_ = 0;
  bool askingKeepBoth_ = false;
  // The viewport shows this holder, the size of the scaled page; the console
  // sits at its top-left with the page's transform, as in a page window. A
  // viewport moves its viewed component itself, and with the console viewed
  // directly a page whose drawing starts away from the origin kept the
  // previous page's offset and was drawn pushed right and clipped (#1151).
  juce::Component consoleHolder_;
  juce::Viewport consoleView_;
  // The room the console page is given in the window, for "Fit window to page".
  juce::Rectangle<int> consoleArea_;
  PageTabs pageTabs_;
  // Pages in windows of their own, to spread a console over several screens.
  std::vector<std::unique_ptr<PageWindow>> pageWindows_;
  // `layout` is the console layout the window shows, -1 for the main window's.
  void openPageWindow(int page, juce::Rectangle<int> bounds = {}, int layout = -1,
                        bool borderless = false, bool touch = false);
  // "main layout", "alternate layout 2 (portrait)": how a layout is offered.
  juce::String layoutName(int layout) const;
  void closePageWindow(PageWindow* window);
  PageWindow* pageWindowFor(int page) const;
  // Where they are now, handed to the processor to be saved with the organ.
  void rememberPageWindows();
  // A load replaces the model the windows draw from: they close first, and
  // come back where they were once the organ is in.
  void closePageWindowsForLoad();
  void restorePageWindows();
  bool pagesCanFloat() const;
  // The pop-out icon on each tab: filled while its page has a window.
  void addPopOutIcons();
  void refreshPopOutIcons();
  // Three menus at the left, named in words (#276): File for organs and
  // recordings, View for what the window shows, Settings for the windows that
  // change how things work, Window for the tool windows beside the console
  // (the couplers, the recorder, the metronome, the tuner, the split keyboard).
  juce::TextButton fileMenu_{TRANS("File")};
  juce::TextButton organMenu_{TRANS("Organ")};
  juce::TextButton viewMenu_{TRANS("View")};
  juce::TextButton settingsButton_{TRANS("Settings")};
  juce::TextButton windowMenu_{TRANS("Window")};
  juce::TextButton helpMenu_{TRANS("Help")};
  // Each menu built with what its choices do: shown under its button on a
  // phone or tablet, in the menu bar on a computer (#1397).
  struct MenuChoice {
    juce::PopupMenu menu;
    std::function<void(int)> act;
  };
  MenuChoice fileMenu();
  MenuChoice organMenu();
  MenuChoice viewMenu();
  MenuChoice windowMenu();
  MenuChoice settingsMenu();
  MenuChoice helpMenu();
  MenuChoice topMenu(size_t index);
  // The room for a menu between the menus and the bottom of the screen.
  int roomBelowMenus() const;
  void showAnswer(const juce::String& text);
  void showUpdateAnswer(const juce::String& latest);
  void showTopMenu(size_t index);
  class TopMenus;
  std::unique_ptr<juce::MenuBarModel> menuModel_;
  // The bar's names in the buttons' font and padding, so each name takes
  // the width the band gave it. Outlives the bar.
  std::unique_ptr<juce::LookAndFeel_V4> menuLook_;
  std::unique_ptr<juce::MenuBarComponent> menuBar_;
  bool macMenuBar_ = false;
  void checkForUpdatesNow();
  void showAbout();
  // Size the window so the console's page fills it, with no margin.
  void fitWindowToPage();
  void toggleKeyboard();
  void toggleSwell();
  // The plain stop list, for a player who cannot see the console: every stop
  // by division, as buttons a screen reader can read. The key that opens it
  // is named in the View menu.
  void toggleStopList();
  // The Couplers window's Extra couplers button: turns them on or off for
  // this organ and loads it again.
  void toggleProgramCouplers();
  // Its Bass and melody couplers button (#1242): the same, for those alone.
  void toggleBassCouplers();
  // What shows the tooltips the controls carry. Without one, none of them ever
  // appeared. On the desktop rather than in the editor, so the combinations
  // window's are shown too. A dialog shows its own (DesktopTooltips).
  DesktopTooltips tooltips_;
  // Opens and closes the combinations window: the player's own pistons, on
  // every organ, floating beside the console rather than drawn over it.

  std::unique_ptr<CombinationsWindow> combinations_;
  // Panels (#237): up to two per organ, each a tab after the console pages or
  // a window of its own. panelWindows_ runs beside panels_, null while that
  // panel is a tab; panelTabs_ maps the tabs after the pages to panels.
  std::vector<std::unique_ptr<PanelView>> panels_;
  std::vector<std::unique_ptr<PanelWindow>> panelWindows_;
  std::vector<int> panelTabs_;
  // The organ's pages that have a tab, in tab order: the player can take a
  // page off the strip (#1293).
  std::vector<int> pageTabPages_;
  void hidePageTab(int page);
  void setPanelTabHidden(int index, bool hidden);
#if MP_HAS_SCORE
  // The score panel: made when it is first opened from the View menu, then
  // kept for the session, a tab after the panels' or a window of its own.
  // Never a window on phones and tablets. The window is declared after the
  // panel so it goes first.
  std::unique_ptr<ScorePanel> score_;
  std::unique_ptr<juce::DocumentWindow> scoreWindow_;
  juce::Rectangle<int> scoreWindowBounds_;
  int scoreTab_ = -1;  // its tab, -1 while it has none
  void showScore();
  void setScoreDetached(bool detached);
#endif

  void loadPanels();
  // The room for a window on the screen beside this window's; empty with one
  // screen alone.
  juce::Rectangle<int> besideScreen() const;
  void savePanels();
  // A detached panel's window place, written to the organ's panels on its
  // own: the rest of the layout waits for Save.
  void savePanelPlace(int index);
  void addPanel();
  void deletePanel(int index);
  // The padlock was closed: what changes the setup ends with it.
  void endSetup();
  // A panel's callbacks, for the place it has now.
  void wirePanel(int index);
  void setPanelDetached(int index, bool detached);
  void rebuildPageTabs();
  void panelItemChosen(int id);

public:
  // The panels part of the View menu: each panel, the console, and new,
  // rename and delete. Item ids from 1000. Public for its test.
  void addPanelItems(juce::PopupMenu& menu);
  // For a test: the player bar.
  PlayerBar& playerBar() { return playerBar_; }
  juce::Button& openPlayerBarButton() { return openPlayerBar_; }
  // View > Arrange top bar: on, the bar's controls are dragged about; the
  // bar is kept in the general settings as it changes.
  void arrangeTopBar(bool on);
  TopBarEditor* topBarEditor() { return topBarEditor_.get(); }
  TopBarExtras& topBarExtras() { return topBarExtras_; }

private:
  // A panel on screen: its tab, or its window brought to the front.
  void showPanel(int index);
  // The first panel and back to the console; a panel made if there is none.
  void togglePanel();
  // The recorder, in a small window of its own above the console (#90): in
  // a settings dialog it took the console away while it recorded.
  std::unique_ptr<juce::DocumentWindow> recorderWindow_;
  void toggleRecorder();
  std::unique_ptr<juce::DocumentWindow> tunerWindow_;
  void toggleTuner();
  // Live statistics (#1421): the computer and the engine while playing.
  std::unique_ptr<juce::DocumentWindow> statisticsWindow_;
  std::unique_ptr<juce::DocumentWindow> midiMonitorWindow_;
  std::unique_ptr<juce::DocumentWindow> virtualDisplaysWindow_;
  void toggleStatistics();
  void toggleMidiMonitor();
  void toggleVirtualDisplays();
  std::unique_ptr<juce::DocumentWindow> controllersWindow_;
  void toggleControllers();
  // The performance check (#1422): the best settings for this computer and
  // this organ, measured on it.
  std::unique_ptr<juce::DocumentWindow> perfCheckWindow_;
  void togglePerfCheck();
  // The metronome beside the console (#1180): stops and couplers stay at
  // hand while it is open, which the Settings window holds back.
  std::unique_ptr<juce::DocumentWindow> metronomeWindow_;
  void showMetronome(bool show);
  // One keyboard playing the whole organ (#358).
  void toggleSplitKeyboard();
  std::unique_ptr<SplitKeyboardWindow> splitWindow_;
  // The couplers in a window of their own (#722).
  void toggleCouplers();
  std::unique_ptr<CouplersWindow> couplersWindow_;
  // The console's tabs learned one after another (#866).
  void showLearnInTurn();
  std::unique_ptr<LearnInTurnWindow> learnInTurn_;
  // The console profile (#866): set up in its window, and offered to each
  // organ as it opens.
  void showConsoleProfile();
  void showProfileMatches();
  void offerConsoleProfile();
  std::unique_ptr<ConsoleProfileWindow> consoleProfile_;
  std::unique_ptr<ProfileMatchWindow> profileMatches_;
  void toggleCombinations();
  // Temperament, pitch and transposer. Labelled with what is in force, so the
  // panel behind it only has to open to change something.
  TuningButton tuningButton_;
  // Releases every key. An organ pipe does not decay, so one stuck note goes
  // on sounding until something stops it -- and the usual causes (a coupler
  // changed mid-chord, a MIDI note-off lost on the cable) leave the player
  // with no key to lift.
  IconButton panicButton_{Icon::Panic, TRANS("Panic"),
                          TRANS("Panic: silence every note still sounding. Right-click to map it to a piston"),
                          juce::Colour(0xfff2c94c)};
  // Every setting written now, the program's and the organ's (#1777).
  IconButton saveStateButton_{Icon::Save, TRANS("Save"),
                              TRANS("Save all settings: the program's and this organ's"),
                              juce::Colour(0xffb8bcc4)};
  // The registration sequencer. Two thumb pistons and a frame number, which is
  // all an organist wants from it: the point of a sequencer is that you press
  // one button without looking. Also mappable to a real console's pistons —
  // see Settings -> MIDI.
  // The names of the console's layouts, for View > Console layout: shown
  // when the organ declares more than one, which most do not.
  juce::StringArray layoutNames_;
  // Draws the console at layout `index`, as a choice the player made: it
  // holds until the window's shape turns.
  void chooseLayout(int index);
  // Whether the console last had a tall room (1), a wide one (0), or no
  // shape yet (-1): the layout is chosen again only when this turns.
  int shapeTall_ = -1;
  // Which manual the on-screen keyboard plays. It used to be hardcoded to
  // channel 1, which on an organ with separated key flow is the PEDAL — so on
  // Nancy the keys played the pedal division and the manuals were unreachable,
  // because her manuals are part of the backdrop photo and have no drawn keys
  // to click.
  juce::ComboBox manual_;
  juce::TextButton stepPrev_{"<"};
  juce::TextButton stepNext_{">"};
  // Momentary (#276): stores what is drawn into the piston or step chosen
  // last. Lit while capture is on from elsewhere -- the console's own Set,
  // the combinations window -- and then a press lets capture go.
  juce::TextButton setter_{TRANS("Set")};
  FrameLabel stepFrame_;
  juce::String frameTip_;  // its own tooltip, while the large number shows the whole line
  // The console already shows the organ's own manuals; a second giant
  // keyboard underneath is duplicate furniture, so it is off by default and
  // there for a machine with no MIDI console attached.
  bool showingKeyboard_ = false;
  // What the main window shows, read by the layout and the View menu alike
  // and changed only by setView(). Shown over a tab, the stop list keeps that
  // tab in underList_ and goes back to it when it is hidden.
  MainView view_;
  MainView underList_;
  // With nothing else chosen: the console, or the stop list of an organ that
  // draws no console.
  MainView baseView() const;
  // The view itself when it can be shown in this window; the base view for a
  // panel or the score in a window of its own, or one no longer there.
  MainView showable(MainView view) const;
  // The view a tab stands for, and the tab a view stands on (-1 for none).
  MainView viewForTab(int tab) const;
  int tabForView(const MainView& view) const;
  // The one way the view changes: the tab strip is moved to match, without
  // a change message, and the window is laid out again.
  void setView(MainView view);
  // The stop list shown over a tab of an organ that draws a console.
  bool stopListOver() const { return view_.kind == MainView::Kind::StopList && console_.hasArtwork(); }
  // One of the console's pages, counting from 0: under the stop list while
  // it is shown, on screen otherwise.
  void showPage(int page);
  // The expression shoes as a strip of faders down the side. Off by default:
  // it took 120px of console width permanently, and on a set that draws its
  // own shoes it was showing the same control twice. Kept because a set whose
  // shoes are not drawn has no other way to work them with a mouse.
  bool showingSwell_ = false;  // from the setting, at the editor's start
  StopJamb jamb_;
  // View > Player bar: the setter, the digits, the steps, General Cancel,
  // the frame and Record under the console, off by default (D#1721).
  PlayerBar playerBar_;
  BarArrow openPlayerBar_{true};  // in the status line while the bar is closed
  // The top bar's controls after the menus: the setting's text they were
  // read from, those this window can show, and the ones beyond the standard
  // bar's.
  std::string topBarSeen_;
  bool lockSeen_ = false;
  std::vector<std::string> topBarKeys_;
  TopBarExtras topBarExtras_;
  std::unique_ptr<TopBarEditor> topBarEditor_;
  void readTopBarSetting();
  bool topBarOffers(const std::string& key) const { 
    if (key == "lock") return proc_.settingsLock().on();
    if (key == "minimise") return onMinimise != nullptr;
    if (key == "quit" || key == "poweroff") return !kMobile && proc_.onPowerRequest != nullptr;
    return key != "fullscreen" || onFullScreen != nullptr;
  }
  ExpressionBar expression_;
  KeyStrip keyboard_;
  juce::Viewport jambView_;
  std::unique_ptr<juce::FileChooser> chooser_;
  juce::String status_;
  // Late audio blocks already written to the log, when, and the slowest since.
  int64_t lateBlocksLogged_ = 0;
  juce::uint32 lateLoggedAt_ = 0;
  double worstBlockSinceLog_ = 0.0;
  bool realtimeRefusalLogged_ = false;
};

} // namespace mp::ui
