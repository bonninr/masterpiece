// Everything to do with combinations, in one window the player can close.
//
// The organ's drawn console and the stop list stay exactly as they are; this
// floats beside them. It holds the player's own pistons (PlayerCombinations):
// the setter, the general cancel, the generals, the stepper, a row of
// divisionals per division, and the combination set in use. Every piston can
// be mapped to MIDI from its right-click menu, so on a real console none of
// this needs to be on screen at all.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "Styles.h"
#include "../mp_audio/MasterpieceProcessor.h"
#include "Mobile.h"

#include <functional>
#include <memory>
#include <vector>

namespace mp::ui {

// How many of the player's buttons there are, and a step fewer or more of
// them: here, and in Settings > MIDI > Combination buttons (#1910).
enum class Pistons : int { Generals, Divisionals, Reversibles, Scoped, Frames };
int pistonCount(const MasterpieceProcessor& p, Pistons kind);
int mostPistons(Pistons kind);
void stepPistonCount(MasterpieceProcessor& p, Pistons kind, int direction);

// A button that also answers a right-click, which is where its MIDI mapping
// lives.
class PistonButton : public juce::TextButton {
public:
  using juce::TextButton::TextButton;
  std::function<void()> onRightClick;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  // Touch: a finger held still opens what a right-click opens, and the
  // piston stays as it was. For a test to fire.
  LongPress& longPress() { return longPress_; }

private:
  LongPress longPress_;
};

// A division's name on its row of divisionals: a right-click links it with
// another division (D#1214).
class RowNameLabel : public juce::Label {
public:
  std::function<void()> onRightClick;
  void mouseDown(const juce::MouseEvent& e) override {
    if (e.mods.isPopupMenu() && onRightClick) onRightClick();
    else juce::Label::mouseDown(e);
  }
};

// The generals' and divisionals' text, grown with View > Piston size: the
// default look stops at 16 px however large the piston (mdehn38, #1221).
class PistonLook : public FollowingLook {
public:
  int percent = 100;
  juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override {
    const float most = 16.0f * static_cast<float>(percent) / 100.0f;
    return juce::Font(juce::FontOptions(juce::jmin(most, static_cast<float>(buttonHeight) * 0.6f)));
  }
  // In the chosen button style, round in the round ones (#1751).
  void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& bg, bool over,
                            bool down) override {
    if (!drawStyledButton(g, b, bg, over, down, true)) FollowingLook::drawButtonBackground(g, b, bg, over, down);
  }
  void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool over, bool down) override {
    if (!drawStyledButtonText(g, b, true)) FollowingLook::drawButtonText(g, b, over, down);
  }
};

// The sequencer's frame readout: a click on it asks for the frame to go to.
class FrameLabel : public juce::Label {
public:
  std::function<void()> onClick;
  // The number alone, as large as the readout is high, amber on black, to
  // read from the bench (fabiomancini67, #1271).
  bool big = false;
  // The level and the general as two numbers in their own colours: the
  // level pale green, the general pale orange (#1553).
  // The sequencer's frame alone in pale orange, dashes before the first (#1640).
  bool large = false;
  juce::String levelNumber, placeNumber;
  void paint(juce::Graphics& g) override {
    if (large) {
      const auto area = getLocalBounds().toFloat();
      if (big) {
        g.setColour(juce::Colour(0xff0b0c0e));
        g.fillRoundedRectangle(area, 4.0f);
      }
      const juce::Font font(
          juce::FontOptions(static_cast<float>(getHeight()) * (big ? 0.69f : 0.64f), juce::Font::bold));
      juce::AttributedString text;
      // Pale tints, so the numbers stay calm on the dark bar, and the width
      // of four spaces between them, so each reads as its own number.
      // The sequencer has no level: its frame stands alone.
      if (levelNumber.isNotEmpty()) {
        text.append(levelNumber, font, juce::Colour(0xffd8f4da));
        text.append("    ", font, juce::Colours::transparentBlack);
      }
      text.append(placeNumber, font, juce::Colour(0xffffe8cf));
      text.setJustification(juce::Justification::centred);
      text.draw(g, area.reduced(3.0f, 0.0f));
      return;
    }
    if (!big) {
      juce::Label::paint(g);
      return;
    }
    const auto area = getLocalBounds().toFloat();
    g.setColour(juce::Colour(0xff0b0c0e));
    g.fillRoundedRectangle(area, 4.0f);
    g.setColour(juce::Colour(0xffffb340));
    g.setFont(juce::Font(juce::FontOptions(area.getHeight() * 0.86f, juce::Font::bold)));
    g.drawFittedText(getText(), getLocalBounds().reduced(3, 0), juce::Justification::centred, 1, 0.6f);
  }
  std::function<void()> onRightClick;
  // Touch: a finger held still opens the menu, as on a piston.
  void mouseDown(const juce::MouseEvent& e) override {
    longPress_.end();
    if (e.mods.isPopupMenu() || !mainTouch() || !onRightClick) return;
    longPress_.onHeld = [this] {
      if (onRightClick) onRightClick();
    };
    longPress_.begin(e.getPosition(), this);
  }
  void mouseDrag(const juce::MouseEvent& e) override {
    if (longPress_.waiting()) longPress_.moved(e.getPosition());
  }
  void mouseUp(const juce::MouseEvent& e) override {
    longPress_.end();
    if (longPress_.held() || scroll_->moved(e)) return;
    // Released on the readout is a click (#1047), held a moment or with the
    // pointer moved a few pixels, as a touchpad click moves it.
    if (!getLocalBounds().contains(e.getPosition())) return;
    if (e.mods.isPopupMenu()) {
      if (onRightClick) onRightClick();
    } else if (onClick) {
      onClick();
    }
  }

private:
  LongPress longPress_;
  juce::SharedResourcePointer<FingerScroll> scroll_;
};

// Asks for a frame number and goes there (#298). A number past the last
// frame holding anything goes to that last frame, unless the setter is on.
void askForFrame(MasterpieceProcessor& p);
// The frame readout's menu: Learn frame numbers takes a program change, and
// from then on each program goes to the frame of its number (D#1214).
void showFrameMenu(MasterpieceProcessor& p, juce::Component& readout);

// A MIDI binding in a menu's words: "Note 36 ch 2", "CC 20 (while held)".
juce::String describeBinding(const MidiBinding& b);

class CombinationsPanel : public juce::Component, private juce::Timer {
public:
  explicit CombinationsPanel(MasterpieceProcessor& p);
  ~CombinationsPanel() override;

  // The pistons are the organ's: its divisions, and how many of each the
  // player keeps. Called after a load and whenever a count changes.
  void rebuild();
  // The height the content wants at a given width, for the window to size to.
  int preferredHeight(int width) const;
  // The width every row needs to be seen whole: the steps, ten generals a
  // line, a division's pistons and its cancel.
  int preferredWidth() const;
  // The column of the names, as wide as the longest heading.
  int nameW() const;
  // After the rows change, a count or the view: the window widens to them.
  std::function<void()> onWidthChanged;
  // What the processor holds now, and the display mode: on the panel's timer.
  void refresh() { refreshState(); }
  // After the window's choice of what to show has changed.
  void showView() { applyView(); }
  // Sized again to its rows, after a name or the piston size changed; the
  // window follows.
  void relayout();

  void paint(juce::Graphics& g) override;
  void resized() override;
  // A click on a section's heading folds it away or opens it again.
  void mouseUp(const juce::MouseEvent& e) override;

  // The sections a heading folds, one bit each, kept in the global file.
  enum Fold { kFoldGenerals = 1, kFoldDivisionals = 2, kFoldReversibles = 4, kFoldScoped = 8 };

private:
  bool folded(Fold f) const { return (proc_.combinationsFolded() & f) != 0; }
  void toggleFold(Fold f);
  // The heading's text with its arrow: open or folded.
  void headingText(juce::Label& l, const juce::String& text, Fold f);
  void timerCallback() override;
  void refreshSets();
  void saveSetAs(const juce::String& name, bool replace);
  void refreshState();
  // Simple or Advanced, as the display mode is (#692). Simple shows the
  // sequencer as the generals: Set, GC, the ten generals, - and + through
  // them and -10 and +10 through their levels. Advanced shows the frames,
  // Insert and Delete, and the player's generals as well.
  void applyView();
  bool sequencerShown() const { return proc_.combinationsView() != 1; }
  bool combinationsShown() const { return proc_.combinationsView() != 2; }
  // Right-click: what a piston is mapped to, and how to map it.
  void showMidiMenu(PistonButton& b, MidiTargetKind kind, Id targetId,
                    bool offerHold);

  MasterpieceProcessor& proc_;
  // Before every piston, so it outlives them.
  PistonLook pistonLook_;

  PistonButton setter_{TRANS("Set")};
  PistonButton generalCancel_{TRANS("GC")};
  PistonButton stepPrev_{"<"};
  PistonButton stepNext_{">"};
  PistonButton stepFirst_{"|<"};
  PistonButton stepOff_{"--"};
  PistonButton stepLast_{">|"};
  PistonButton stepAgain_{TRANS("Again")};
  PistonButton stepBack10_{"-10"};
  // Frames 1 to 9 and 10 (the 0 key), in a row under the sequencer's own.
  std::array<std::unique_ptr<PistonButton>, 10> digits_;
  PistonButton stepForward10_{"+10"};
  // The frames by two figures (#1795): 00 to 99 in rows of ten, none until the
  // player asks, and a hundred frames back or on.
  juce::Label framesLabel_;
  juce::TextButton fewerFrames_{"-"}, moreFrames_{"+"};
  PistonButton stepBack100_{"-100"}, stepForward100_{"+100"};
  std::vector<std::unique_ptr<PistonButton>> hundred_;
  bool framesShown() const { return sequencerShown() && !levels_; }
  int frameRows() const { return (static_cast<int>(hundred_.size()) + 9) / 10; }
  FrameLabel frame_;
  // The level of ten generals in use, in the Simple view.
  juce::Label level_;
  bool simple_ = false;
  // The stepper as levels of generals (#1246): always in the simple view, and
  // by the style box in the other.
  bool levels_ = false;
  static constexpr int kStyleW = 150;
  juce::ComboBox style_;
  juce::TextButton fewerLevel_{"-"}, moreLevel_{"+"};
  juce::Label levelSize_;
  juce::TextButton insertFrame_{TRANS("Insert")};
  juce::TextButton deleteFrame_{TRANS("Delete")};

  juce::Label generalsLabel_;
  juce::TextButton fewerGenerals_{"-"};
  juce::TextButton moreGenerals_{"+"};
  // Ready-made registrations from the stop names (#1221).
  juce::TextButton readyMade_{TRANS("Ready-made...")};
  std::vector<std::unique_ptr<PistonButton>> generals_;

  // Reversible pistons (#1329): each draws its stops, and pushes them in at
  // the next press. Shown ten to a line, none until the player asks.
  juce::Label reversiblesLabel_;
  juce::TextButton fewerReversibles_{"-"};
  juce::TextButton moreReversibles_{"+"};
  std::vector<std::unique_ptr<PistonButton>> reversibles_;
  int reversibleRows() const { return (static_cast<int>(reversibles_.size()) + reversiblesPerRow() - 1) / reversiblesPerRow(); }
  // Named (D#1725): wide two-line pistons, five to a line, as named generals.
  bool namedReversibles() const;
  int reversiblesPerRow() const;
  static constexpr int kReversiblesPerRow = 10;

  // Scoped pistons (D#1653): small numbered pistons ten to a line, each line
  // with a label of the player's own, and Show scope and Set scope.
  juce::Label scopedLabel_;
  juce::TextButton fewerScoped_{"-"};
  juce::TextButton moreScoped_{"+"};
  PistonButton showScope_{TRANS("Show scope")};
  PistonButton setScope_{TRANS("Set scope")};
  std::vector<std::unique_ptr<PistonButton>> scoped_;
  std::vector<std::unique_ptr<juce::Label>> scopedRowNames_;
  int scopedRows() const { return (static_cast<int>(scoped_.size()) + scopedPerRow() - 1) / scopedPerRow(); }
  // Named (D#1725): five to a line, so a row of ten and its label take two.
  bool namedScoped() const;
  int scopedPerRow() const;
  static constexpr int kScopedPerRow = PlayerCombinations::kScopedPerRow;

  juce::Label divisionalsLabel_;
  juce::TextButton fewerDivisionals_{"-"};
  juce::TextButton moreDivisionals_{"+"};
  // "Pedal combinations coupled": the chosen manual's divisionals take the
  // Pedal's of the same number with them. Shown when the organ has both.
  PistonButton pedalCoupler_;
  // The divisionals' own level (#1640): on and off, and a step down or up.
  PistonButton divOwnLevel_;
  PistonButton divLevelDown_{"-"}, divLevelUp_{"+"};
  juce::Label divLevel_;
  juce::ComboBox pedalManual_;
  std::vector<Id> pedalManuals_;
  struct DivisionRow {
    Id divisionId = 0;
    std::unique_ptr<RowNameLabel> name;
    std::vector<std::unique_ptr<PistonButton>> pistons;
    std::unique_ptr<PistonButton> cancel;
  };
  std::vector<DivisionRow> divisions_;

  // The player's crescendo (#1221), on an organ with none of its own.
  juce::Label crescendoLabel_;
  PistonButton crescendoDown_{"<"}, crescendoUp_{">"};
  juce::Label crescendoStep_;
  juce::TextButton crescendoClear_{TRANS("Clear step")};
  juce::TextButton crescendoFill_{TRANS("Ready-made...")};
  bool crescendoShown() const;

  juce::Label setLabel_;
  juce::ComboBox setBox_;
  juce::TextButton setNew_{TRANS("Save as...")};
  juce::TextButton setDelete_{TRANS("Delete")};
  std::vector<std::string> setNames_;
  std::unique_ptr<juce::AlertWindow> setPrompt_;
  // A general's name (#1214): asked for from its menu, and shown on the
  // piston in place of its number, the number in the tooltip.
  std::unique_ptr<juce::AlertWindow> namePrompt_;
  void nameGeneral(int n);
  void labelGeneral(juce::Button& b, int n) const;
  // The generals' pistons: wide, on two lines, once any is named (#1248).
  bool namedGenerals() const;
  int generalW() const;
  int generalH() const;
  int generalsPerRow() const;
  int generalRows(int count) const;
  // Divisionals named the same way (JPIL04, #1221): once any has a name, all
  // their pistons are as wide as named generals, five to a line.
  void nameDivisional(Id divisionId, int n);
  // Reversibles' and scoped pistons' own names (D#1725).
  void labelReversible(juce::Button& b, int n) const;
  void labelScoped(juce::Button& b, int n) const;
  void askName(const juce::String& title, const juce::String& hint, const std::string& now,
               std::function<void(const juce::String&)> save);
  // Shows the question in namePrompt_; `save` gets the name typed.
  void answerName(std::function<void(const juce::String&)> save);
  void labelDivisional(juce::Button& b, Id divisionId, int n) const;
  // The pistons' size from View > Piston size: 1, 1.4 or 1.8 times.
  int scaled(int px) const;
  int divisionalW() const;
  int divisionalH() const;
  int divisionalsPerRow() const;
  int divisionalRows() const;

  juce::Label note_;
};

class CombinationsWindow : public juce::DocumentWindow {
public:
  explicit CombinationsWindow(MasterpieceProcessor& p);
  void closeButtonPressed() override;
 #if JUCE_LINUX
  void minimisationStateChanged(bool isNowMinimised) override;
 #endif
  void moved() override;
  void resized() override;

  CombinationsPanel& panel() { return *panel_; }
  // Shown or hidden, remembered per organ.
  void showOrHide(bool show);
  // Back where the player left it on this organ. The first time, beside the
  // main window, and open only when the organ has no pistons of its own.
  void place(juce::Rectangle<int> besideThis, bool openFirstTime);

  // Above every window: always when the player asks, otherwise while this
  // program is in front.
  bool onTopNow() const {
    return proc_.combinationsOnTop() || floatsNow();
  }

private:
  // The three boxes above the pistons, from what the processor holds now.
  void refreshToggles();
  void remember();
  // The width the boxes and the pistons need, as far as the screen allows;
  // a window narrower than that is widened, and kept at least that wide.
  int neededWidth() const;
  void widenToFit();
  MasterpieceProcessor& proc_;
  // The checkbox above the pistons, then the pistons.
  struct Content : juce::Component {
    std::function<void()> layout;
    void resized() override {
      if (layout) layout();
    }
  } content_;
  juce::ToggleButton onTop_{TRANS("Always on top")};
  juce::ToggleButton setOff_{TRANS("Set turns off after storing")};
  juce::ToggleButton leaveBass_{TRANS("Pistons leave the bass coupler")};
  juce::ToggleButton stayLit_{TRANS("Pistons stay lit until another is pressed")};
  // Moved here from Settings > MIDI: it works on every press, the mouse's too (#1692).
  juce::ToggleButton emptyClears_{TRANS("Empty combinations clear the stops")};
  juce::ComboBox show_;
  juce::Viewport viewport_;
  std::unique_ptr<CombinationsPanel> panel_;
  bool placing_ = true;  // until constructed: sizing is not the player moving it
  // Whether the player has the window open, which is not the same as whether
  // it is visible: shutting the app down hides it, and reading that back as
  // "closed" meant a window left open never came back.
  bool open_ = false;
 #if JUCE_LINUX
  // Some compositors (labwc, the Raspberry Pi OS desktop) minimise a window
  // without moving or resizing it, so JUCE never calls
  // minimisationStateChanged. While the window is open this looks at its
  // state four times a second instead.
  //
  // JUCE's Linux windows refuse a click wherever another of its windows that
  // is still visible lies above them, and a minimised window is still
  // visible: the console took no touch or click on the area the window had
  // left (#1639). Minimised, the window waits far off the screen, its place
  // unsaved; restored, it comes back where it was.
  struct MinimiseWatch : juce::Timer {
    static constexpr int kParked = 30000;
    CombinationsWindow* window = nullptr;
    bool away = false;  // minimised and parked off the screen
    juce::Point<int> home;
    void timerCallback() override;
    void comeBack();
  } minimiseWatch_;
 #endif
};

} // namespace mp::ui
