// SPDX-License-Identifier: GPL-3.0-only
// The optional toolbars (#1746): themed rows of controls beside the top band,
// each switched on from View > Toolbars and set up in the toolbar window.
// The top band itself stays as it is.
//
// The setup is plain data: which toolbars show, on which edge, and which of
// their items in which order. It reads and writes as one line of the general
// settings, and the layout is worked out from the window's size alone, so a
// test can check both with no window.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../mp_audio/MasterpieceProcessor.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mp::ui {

// Docked along one of the window's edges, or floating in a window of its own.
enum class ToolbarEdge { Top, Bottom, Left, Right, Floating };

// One toolbar of the catalogue: its key in the settings, its name, and every
// item it can hold, in their first order.
struct ToolbarInfo {
  std::string key;
  const char* name;  // in English; shown translated
  std::vector<std::string> items;
};
// Every toolbar, in the order they stack.
const std::vector<ToolbarInfo>& toolbarCatalog();
const ToolbarInfo* findToolbar(const std::string& key);
// An item's name as the setup window lists it.
juce::String toolbarItemName(const std::string& item);

struct ToolbarConfig {
  std::string key;
  bool shown = false;
  ToolbarEdge edge = ToolbarEdge::Top;
  std::vector<std::string> items;  // the items shown, in order
  // The floating window's place on the desktop; empty until it first floats.
  juce::Rectangle<int> floatBounds;
  bool operator==(const ToolbarConfig&) const = default;
};

// One entry per toolbar of the catalogue, in its order.
struct ToolbarSetup {
  std::vector<ToolbarConfig> bars;
  bool operator==(const ToolbarSetup&) const = default;
  ToolbarConfig* find(const std::string& key);
  const ToolbarConfig* find(const std::string& key) const;
};

// Every toolbar hidden, at the top, with all its items.
ToolbarConfig defaultToolbar(const std::string& key);
ToolbarSetup defaultToolbarSetup();
// "perf:1:top:load,voices;midi:0:float:lights:40,60,220,90" -- the toolbars
// in catalogue order, with the floating window's place last when it has one.
// Reading drops what it does not know and fills in what is missing.
std::string writeToolbarSetup(const ToolbarSetup& setup);
ToolbarSetup readToolbarSetup(const std::string& text);
const char* edgeKey(ToolbarEdge edge);

// The height of a toolbar along the top or bottom, and the width of one at
// the left or right.
constexpr int kToolbarRowHeight = 32;
constexpr int kToolbarColumnWidth = 132;
// The height of an item in a column.
constexpr int kToolbarItemHeight = 26;

// A docked toolbar's wish: its edge, its length along the edge (width in a
// row, height in a column) and its depth across it (the column width).
struct ToolbarFit {
  ToolbarEdge edge = ToolbarEdge::Top;
  int length = 0;
  int depth = kToolbarRowHeight;
};

// Takes the shown toolbars' room from `area`, each at the size it asks for:
// along the top and bottom they sit side by side in a row, a new row when
// the next one no longer fits, across the whole width; at the left and right
// they stack in a column as wide as its widest, a new column when the next
// one no longer fits, between the rows. Catalogue order throughout. The
// result holds one rectangle per entry of `fits`; a floating one gets an
// empty rectangle.
std::vector<juce::Rectangle<int>> layoutToolbars(juce::Rectangle<int>& area, const std::vector<ToolbarFit>& fits);

// Where a toolbar dragged by its grip lands: on the window edge nearest the
// pointer when the pointer is within `threshold` of it, else floating. All in
// screen coordinates.
constexpr int kToolbarSnapDistance = 40;
ToolbarEdge snapToolbar(juce::Point<int> pointer, juce::Rectangle<int> window, int threshold = kToolbarSnapDistance);

// `bounds` moved onto the screen it overlaps most, or the first screen when
// it overlaps none, and cut down to fit: a floating toolbar saved on a screen
// since unplugged comes back on one still there.
juce::Rectangle<int> keepOnScreen(juce::Rectangle<int> bounds, const std::vector<juce::Rectangle<int>>& screens);

// A floating toolbar's first window size, title bar included, about square
// for items of these widths.
constexpr int kToolbarFloatTitle = 18;
juce::Rectangle<int> floatingToolbarSize(const std::vector<int>& widths);

// What the toolbars ask of the window around them.
struct ToolbarActions {
  std::function<void()> set;                 // the band's Set
  std::function<void()> openOrgan;           // File > Open
  std::function<void(const juce::String&)> organSettings;  // Organ settings, on a tab
  std::function<void(const juce::String&)> settings;       // Settings, on a tab
  std::function<void(juce::Component&)> tuning;            // the tuning call-out
  std::function<void()> recorder;            // the recorder window
};

// One toolbar on screen: its items in a row, or in a column at the left or
// right edge.
// The widths of a row's items: the widths they ask for when they fit in
// `room` with `gap` between them, else each cut down by the same share.
std::vector<int> fitToolbarItems(const std::vector<int>& wanted, int room, int gap);

class Toolbar final : public juce::Component, private juce::Timer {
public:
  Toolbar(MasterpieceProcessor& p, ToolbarActions& actions);
  ~Toolbar() override;
  // Builds the items again when they changed.
  void configure(const ToolbarConfig& config);
  const ToolbarConfig& config() const { return config_; }
  bool vertical() const { return config_.edge == ToolbarEdge::Left || config_.edge == ToolbarEdge::Right; }
  bool floating() const { return config_.edge == ToolbarEdge::Floating; }
  void paint(juce::Graphics& g) override;
  void resized() override;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  // The grip it is dragged by, and the widths its items ask for.
  juce::Rectangle<int> grip() const;
  std::vector<int> itemWidths() const;
  // Its size docked: along a row, or in a column.
  ToolbarFit fit() const;

  // A drag by the grip, with the pointer on the screen: moving, then let go.
  std::function<void(Toolbar&, juce::Point<int>)> onGripDrag;
  std::function<void(Toolbar&, juce::Point<int>)> onGripDrop;

  // An item on screen: its component, the width it asks for in a row, and
  // what refreshes it.
  struct Item {
    std::string key;
    std::unique_ptr<juce::Component> component;
    int width = 80;
    std::function<void()> refresh;
  };

private:
  void timerCallback() override;
  Item makeItem(const std::string& key);

  MasterpieceProcessor& proc_;
  ToolbarActions& actions_;
  ToolbarConfig config_;
  std::vector<Item> items_;
  bool configured_ = false;
  bool dragging_ = false;
  std::unique_ptr<juce::LookAndFeel> look_;
};

// A floating toolbar's own small window, on top of the others. It reports
// each move and resize, and its close button.
class ToolbarFloatWindow final : public juce::DocumentWindow {
public:
  ToolbarFloatWindow(Toolbar& bar, const juce::String& name, std::function<void(juce::Rectangle<int>)> onMoved,
                     std::function<void()> onClose);
  ~ToolbarFloatWindow() override;
  void closeButtonPressed() override;
  void moved() override;
  void resized() override;

private:
  std::function<void(juce::Rectangle<int>)> onMoved_;
  std::function<void()> onClose_;
};

// The edge a dragged toolbar will dock on, lit while the pointer is near it.
class ToolbarDockHint final : public juce::Component {
public:
  ToolbarDockHint() { setInterceptsMouseClicks(false, false); }
  void paint(juce::Graphics& g) override;
};

// The MIDI lights: one blinks on each message in, the other on each message
// out. Shared by the top bar and the MIDI toolbar.
class MidiLights final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer {
public:
  explicit MidiLights(MasterpieceProcessor& p);
  ~MidiLights() override;
  void paint(juce::Graphics& g) override;
  void mouseUp(const juce::MouseEvent&) override;
  std::function<void()> onClick;

private:
  void timerCallback() override;
  MasterpieceProcessor& proc_;
  uint32_t seenIn_ = 0, seenOut_ = 0;
  int litIn_ = 0, litOut_ = 0;  // frames left lit
};

// The toolbar window: a switch, an edge and the items of each toolbar.
class ToolbarSetupPanel final : public juce::Component,
                                public juce::DragAndDropContainer,
                                private juce::ListBoxModel {
public:
  ToolbarSetupPanel(ToolbarSetup setup, std::function<void(const ToolbarSetup&)> apply);
  void resized() override;

private:
  int getNumRows() override;
  void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
  void listBoxItemClicked(int row, const juce::MouseEvent&) override;
  juce::var getDragSourceDescription(const juce::SparseSet<int>& rows) override;
  void showBar(int index);
  void changed();
  // The items of the toolbar shown: those in use in their order, then the
  // rest of the catalogue's.
  std::vector<std::pair<std::string, bool>> rows() const;
  void moveItem(int from, int to);

  class DropList;
  ToolbarSetup setup_;
  std::function<void(const ToolbarSetup&)> apply_;
  int bar_ = 0;
  juce::ComboBox barChoice_;
  juce::ToggleButton shown_{TRANS("Show this toolbar")};
  juce::Label edgeLabel_;
  juce::ComboBox edge_;
  std::unique_ptr<DropList> list_;
  juce::TextButton reset_{TRANS("Reset")};
  juce::Label hint_;
};

}  // namespace mp::ui
