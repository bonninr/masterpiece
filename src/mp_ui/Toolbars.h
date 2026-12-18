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

enum class ToolbarEdge { Top, Bottom, Left, Right };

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
// "perf:1:top:load,voices;midi:0:bottom:lights" -- the toolbars in catalogue
// order. Reading drops what it does not know and fills in what is missing.
std::string writeToolbarSetup(const ToolbarSetup& setup);
ToolbarSetup readToolbarSetup(const std::string& text);
const char* edgeKey(ToolbarEdge edge);

// The height of a toolbar along the top or bottom, and the width of one at
// the left or right.
constexpr int kToolbarRowHeight = 32;
constexpr int kToolbarColumnWidth = 132;

// Takes each shown toolbar's room from `area`, in catalogue order: the top
// and bottom ones first, across the whole width, then the left and right
// ones between them. The result holds one rectangle per entry of `edges`.
std::vector<juce::Rectangle<int>> layoutToolbars(juce::Rectangle<int>& area, const std::vector<ToolbarEdge>& edges);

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
// The widths of a row's items: each its share of `room` by the width it
// asks for, `gap` between them, the last one ending at the row's end.
std::vector<int> stretchToolbarItems(const std::vector<int>& wanted, int room, int gap);

class Toolbar final : public juce::Component, private juce::Timer {
public:
  Toolbar(MasterpieceProcessor& p, ToolbarActions& actions);
  ~Toolbar() override;
  // Builds the items again when they changed.
  void configure(const ToolbarConfig& config);
  const ToolbarConfig& config() const { return config_; }
  bool vertical() const { return config_.edge == ToolbarEdge::Left || config_.edge == ToolbarEdge::Right; }
  void paint(juce::Graphics& g) override;
  void resized() override;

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
