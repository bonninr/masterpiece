// Panels: the organ as plain rectangles, for touchscreens (#237).
//
// A panel shows the organ's sections -- each division's stops, couplers and
// tremulant, the organ's own pistons, its expression controls -- as equal
// rectangles with the name in the middle. A bar along the top switches whole
// sections on and off; every section that is on is shown side by side, so all
// of them on is the whole organ on one screen. An edit mode hides single
// elements. An organ has up to ten panels, each a tab beside the console pages
// or a window of its own on any screen, and Save keeps how each is set up.
//
// Every element stands for something the organ already has, so its MIDI
// mapping is that stop's, piston's or control's own.
#pragma once

#include "../mp_audio/MasterpieceProcessor.h"
#include "Mobile.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <map>
#include <set>
#include <string>
#include <algorithm>
#include <vector>

namespace mp::ui {

// One rectangle.
struct PanelElement {
  enum class Kind { Stop, Switch, Piston, Control };
  Kind kind = Kind::Stop;
  // A stop's id; a coupler's or tremulant's switch; a piston's switch; a
  // continuous control.
  Id id = 0;
  std::string name;     // "Trompete"
  std::string footage;  // "8'", empty when the name has none
  // A coupler, the organ's or an extra one: what the Couplers window lists.
  bool coupler = false;
  // Saved with the panel to say which elements are hidden: kind and id,
  // "s12", "w340", "p501", "c7".
  std::string key() const;
};

// One column of the panel: a division, the pistons, or the controls.
struct PanelSection {
  enum class Kind { Division, Presets, Controls, Other, Program };
  Kind kind = Kind::Division;
  Id divisionId = 0;
  std::string key;    // "d801", "presets", "controls", "other"
  std::string title;  // shown on the section bar and over the column
  std::vector<PanelElement> elements;
};

// The organ as panel sections, in its own order: each division with its
// stops, then the couplers that feed it, then its tremulant; the organ's own
// pistons; its swells and crescendo. A coupler or tremulant that cannot be
// placed in a division goes to a last section, "Other".
std::vector<PanelSection> panelSections(const MasterpieceProcessor& p);
// Drops a division's prefix shared by most of its elements' names.
void dropSharedPrefix(PanelSection& section);

// "Trompete harm. 8'" -> "Trompete harm.", "8'". Recognises footages written
// with a prime or an apostrophe, whole or fractional ("2 2/3'", "1 1/3"),
// and roman ranks for mixtures ("IV").
void splitFootage(const std::string& label, std::string& name, std::string& footage);

// How one panel is set up. New sections and elements show by default: the
// layout lists what was switched off, so an organ updated with more stops
// shows them without a visit to edit mode.
struct PanelLayout {
  std::set<std::string> sectionsOff;
  std::set<std::string> hidden;
  // Names the player gave elements, by element key: a switch the organ names
  // "SW_GO_TRMLT" can read "Tremulant" (#276). The organ's own name otherwise.
  std::map<std::string, std::string> names;
  // Sections whose elements the player moved: the keys in the order chosen,
  // by section key. An element not listed comes after them, as the organ has it.
  std::map<std::string, std::vector<std::string>> order;
  // The panel's own name, on its tab and its window; "Panel 1" when empty.
  std::string title;
  bool detached = false;
  bool tabHidden = false;  // off the tab strip; the View menu brings it back
  int x = 0, y = 0, w = 0, h = 0;  // the detached window, when it is one
  int scheme = 0;                  // PanelScheme, as a number
  // The panel's size, as a percentage of the sizes it had before: 100 is
  // today's sizes exactly, and the player may choose from 50 to 250 in
  // steps of ten.
  int scale = 100;
  // Whether the panel fits itself to the window instead, whatever size the
  // player chose.
  bool fitToWindow = false;
  // Whether the panel is worked with a finger: a press held still opens an
  // element's mapping, and a stop changes as the finger lifts.
  bool touch = false;

  std::string toText() const;
  bool fromText(const std::string& text);
  bool operator==(const PanelLayout& o) const;
};

// The sections' elements in the order the layout gives them.
void orderSections(std::vector<PanelSection>& sections, const PanelLayout& layout);
// Moves the element `from` to the place of `to`, in one section, and writes
// the section's order into the layout. False when either is not in it.
bool moveElement(PanelSection& section, PanelLayout& layout, const std::string& from, const std::string& to);

// Up to ten panels per organ, in Masterpiece/organs/<organ>.mppanels. The
// View menu numbers them in blocks of a hundred, so the count stays below that.
std::vector<PanelLayout> loadPanelLayouts(const MasterpieceProcessor& p);
bool savePanelLayouts(const MasterpieceProcessor& p, const std::vector<PanelLayout>& panels);
constexpr int kMaxPanels = 10;

// What an organ with no panel of its own opens on (Settings > General): every
// section on one panel, sized to the window; or, by halves, the first sections
// there and the others on a second panel with a window of its own, cut where
// the two hold the most equal number of elements. One section alone is not cut.
std::vector<PanelLayout> openingPanels(const std::vector<PanelSection>& sections, bool halves);

// Colours. In every scheme the text contrasts with its rectangle, lit or not.
enum class PanelScheme { Dark = 0, Light = 1, HighContrast = 2, ByDivision = 3 };
juce::StringArray panelSchemeNames();

// The panel itself.
class PanelView : public juce::Component, private juce::Timer {
public:
  PanelView(MasterpieceProcessor& p, int index, PanelLayout layout);
  ~PanelView() override;

  // Build again from the organ, after a load.
  void rebuild();
  const PanelLayout& layout() const { return layout_; }
  // For the tests: where the cells are, in the panel's body, and the size of
  // the part of it the window shows.
  std::vector<juce::Rectangle<int>> cellBoundsForTest() const {
    std::vector<juce::Rectangle<int>> out;
    for (auto* c : cells_) out.push_back(c->getBounds());
    return out;
  }
  juce::Component* cellForTest(int i) const { return cells_[i]; }
  juce::Rectangle<int> viewAreaForTest() const {
    return {viewport_.getMaximumVisibleWidth(), viewport_.getMaximumVisibleHeight()};
  }
  // For a test: edit mode, as the Edit button sets it.
  void setEditingForTest(bool on) { setEditing(on); }
  void setScaleForTest(int at) { setScale(at); }
  juce::String saveTextForTest() const { return save_.getButtonText(); }
  bool hasUnsavedChanges() const { return !(layout_ == saved_); }
  // Keep the current setup as saved (after the editor wrote it), and the Save
  // button loses its asterisk.
  void markSaved() {
    saved_ = layout_;
    changed();
  }
  // Its name: the player's, or "Panel <n>".
  juce::String title() const;
  // Its place among the organ's panels, after one before it was deleted.
  void setIndex(int index) { index_ = index; }
  // Set by the editor: the panel was renamed, so its tab and window follow.
  std::function<void()> onRenamed;
  // Ask for a new name for the panel.
  void askForTitle();
  // The panel's new name, saved at once (#1430): a reload kept the old one
  // unless Save was pressed after.
  void rename(const juce::String& name);
  // The name this panel shows for one element; empty gives it the organ's name
  // back. `keep` saves it at once, as the right-click menu does (D#1890).
  void nameElement(const PanelElement& e, const juce::String& name, bool keep);
  // Set by the editor: write every panel's layout now.
  std::function<void()> onSave;
  // Set by the editor: detach into a window, or come back to the tab strip.
  std::function<void()> onDetachToggle;
  void setDetached(bool detached);
  // Where its window is, kept with the layout.
  void setWindowBounds(juce::Rectangle<int> b) {
    layout_.x = b.getX(); layout_.y = b.getY(); layout_.w = b.getWidth(); layout_.h = b.getHeight();
  }
  // The same, written down as it is: moving the window is not an edit, and
  // Save keeps no asterisk for it.
  // Off the tab strip, or back on it. In the saved copy too: not an edit of
  // the panel, which may have some not saved yet.
  void setTabHidden(bool hidden) { layout_.tabHidden = saved_.tabHidden = hidden; }
  void keepWindowPlace(juce::Rectangle<int> b) {
    setWindowBounds(b);
    saved_.x = layout_.x; saved_.y = layout_.y; saved_.w = layout_.w; saved_.h = layout_.h;
  }

  void resized() override;
  void paint(juce::Graphics& g) override;
  bool keyPressed(const juce::KeyPress& key) override;
  // Touch: a finger held still opens an element's mapping, and a stop
  // changes as the finger lifts (LongPress). On where touchInput() says.
  void setTouchInput(bool on) { touch_ = on; }
  bool touchInputOn() const { return touch_; }
  // The same from the panel's own setting, kept with its layout.
  void setTouch(bool on);

private:
  class Cell;
  class Fader;
  void timerCallback() override;
  void layoutSections();
  void setEditing(bool editing);
  void changed();
  // Ask for a new name for one element, and `keep` it at once.
  void askForName(const PanelElement& e, bool keep = false);
  // The element as shown: the player's name when it has one.
  PanelElement shown(const PanelElement& e) const;

  MasterpieceProcessor& proc_;
  int index_ = 0;
  PanelLayout layout_, saved_;
  std::vector<PanelSection> sections_;
  bool editing_ = false;
  bool relayingOut_ = false;  // layoutSections, once more for a view that changed
  int editScale_ = 100;       // the fitted size kept through edit mode
  bool touch_ = touchInput();
  // A drag that began on a stop or switch: each one it passes over is set the
  // way the first went (1 on, 0 off, -1 no drag).
  int dragState_ = -1;
  // The element the drag is on: set once as the pointer enters it, since the
  // state shown lags a moment behind a change.
  const juce::Component* dragOn_ = nullptr;
  // Edit mode: the element whose place the one being dragged would take.
  juce::Component::SafePointer<juce::Component> dropOn_;
  void setDropOn(juce::Component* c);

  // Tick boxes: each shows or hides its section, and read as switches where
  // buttons were taken for tabs (#634).
  juce::OwnedArray<juce::ToggleButton> sectionButtons_;
  juce::TextButton edit_{TRANS("Edit")}, save_{TRANS("Save")}, detach_{TRANS("Detach")}, rename_{TRANS("Rename")};
  juce::ComboBox scheme_;
  juce::Viewport viewport_;
  juce::Component body_;
  juce::OwnedArray<juce::Label> titles_;
  juce::OwnedArray<juce::Component> cells_;

  // The size the panel is drawn at, as a percentage of today's sizes.
  int scale() const;
  // The largest size at which the panel's cells fit the window, in steps of
  // five per cent.
  int fittedScale() const;
  // How far the panel's cells reach at a size: the width and the height
  // they need.
  void extentAt(int scale, int& width, int& height) const;
  // Every size of the panel at a scale, shared by the layout and the fit so
  // the two can never disagree.
  struct Geometry {
    int columnW = 170, cellH = 58, faderH = 220, cellMinW = 104, faderMinW = 90;
    int top = 30, titleH = 22;
    int columnsFor(bool faders) const {
      return std::max(1, (columnW - 8) / std::max(1, faders ? faderMinW : cellMinW));
    }
  };
  Geometry geometryAt(int scale) const;
  std::vector<size_t> shownSections() const;
  // The size the player chose, one step up or down, or as it was.
  void setScale(int scale);
  // The size, in the bar, and what it is now.
  void refreshSizeControls();

  juce::TextButton smaller_{"-"}, bigger_{"+"};
  juce::Label size_{};
  juce::ToggleButton fit_{TRANS("Fit")}, finger_{TRANS("Touch")};
};

// A panel in a window of its own.
class PanelWindow : public juce::DocumentWindow, private juce::Timer {
public:
  PanelWindow(const juce::String& title, PanelView& view);
  void closeButtonPressed() override;
  void moved() override;
  void resized() override;
  std::function<void()> onClose;
  // Called once the window has stopped moving or changing size.
  std::function<void()> onPlaced;

private:
  void timerCallback() override;
};

}  // namespace mp::ui
