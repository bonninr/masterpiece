// SPDX-License-Identifier: GPL-3.0-only
// The parts the Settings and Organ windows are made of (D#1214): sections
// with pages inside them, a page rebuilt when what it shows changed elsewhere,
// and the lists of buttons and controls with what works each on the console.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

#include "../mp_audio/MasterpieceProcessor.h"
#include "Scopes.h"

#include <functional>
#include <memory>
#include <vector>

namespace mp::ui {

enum class Pistons : int;  // CombinationsWindow.h

// Tabs in two rows: sections, and in a section the pages it holds. A section
// can be a page itself. Pages are named once in a window, so a page is found
// by its name alone.
class SectionTabs : public juce::TabbedComponent {
public:
  explicit SectionTabs(juce::Colour background);
  ~SectionTabs() override;
  // The look of both rows' names; set before the first section.
  void setNamesLook(juce::LookAndFeel* look);
  // A page with a tab of its own in the first row.
  void addPage(const juce::String& name, juce::Component& content);
  // A page inside a section, made with its first page.
  void addPage(const juce::String& section, const juce::String& name, juce::Component& content);
  // Opens the page or the section of this name; false when there is none.
  bool showTab(const juce::String& name);
  // The page in front, a section's own name when it is a page itself.
  juce::String currentTab() const;
  juce::StringArray pages() const;

private:
  juce::TabbedComponent* sectionAt(int index) const { return dynamic_cast<juce::TabbedComponent*>(getTabContentComponent(index)); }
  juce::Colour background_;
  juce::LookAndFeel* names_ = nullptr;
  std::vector<std::unique_ptr<juce::TabbedComponent>> sections_;
};

// Tells a page that it came into sight or left it, whatever holds it: a tab
// inside a tab, a frame, a view that scrolls. JUCE's visibilityChanged() tells
// only the part that a tab holds directly.
class ShownWatcher final : private juce::ComponentMovementWatcher {
public:
  ShownWatcher(juce::Component& page, std::function<void()> changed)
      : juce::ComponentMovementWatcher(&page), changed_(std::move(changed)) {}

private:
  using juce::ComponentMovementWatcher::componentMovedOrResized;
  using juce::ComponentMovementWatcher::componentVisibilityChanged;
  void componentMovedOrResized(bool, bool) override {}
  void componentPeerChanged() override {}
  void componentVisibilityChanged() override { changed_(); }
  std::function<void()> changed_;
};

// A page made when it is first seen, and made again when `signature` reads
// otherwise than when it was made: an output added on another page, another
// organ loaded. It scrolls when the window is shorter than it.
class RebuiltPage : public juce::Component, private juce::Timer {
public:
  // `least`, for contents with a list that scrolls by itself: they take the
  // page's height down to this one, in place of the height they come with.
  // `keepWidth`, for contents in fixed columns: a page narrower than they come
  // scrolls to the last column.
  RebuiltPage(std::function<std::unique_ptr<juce::Component>()> make, std::function<juce::String()> signature,
              int least = 0, bool keepWidth = false);
  ~RebuiltPage() override;
  void resized() override;
  void parentHierarchyChanged() override { check(); }
  void visibilityChanged() override { check(); }
  // Makes the page now, for tests and pictures.
  juce::Component* content();
  // The height the contents came with, 0 before they are made; told of each
  // making, for a page this one is a part of.
  int naturalHeight() const { return natural_; }
  std::function<void()> onBuilt;

private:
  void timerCallback() override { check(); }
  void check();
  void build();
  std::function<std::unique_ptr<juce::Component>()> make_;
  std::function<juce::String()> signature_;
  juce::String made_;
  int least_ = 0;
  bool keepWidth_ = false;
  int natural_ = 0, naturalWidth_ = 0;
  std::unique_ptr<juce::Component> content_;
  juce::Viewport view_;
};

// What a page of the mixer's settings follows: the organ, the outputs with
// their names, and the speaker groups.
juce::String organSignature(const MasterpieceProcessor& p);
juce::String outputsSignature(const MasterpieceProcessor& p);

// A program or combination button's name, as its window titles it.
juce::String programButtonName(const MasterpieceProcessor& p, MidiTargetKind kind, Id id);

// A pedal of the console by its name in Settings.
juce::String consolePedalName(int n);

// Buttons and controls in a list, each with what works it, learned from one
// place: one, or a run of them in turn.
class MidiListPanel : public juce::Component, private juce::ListBoxModel, private juce::Timer {
public:
  enum class Of {
    ProgramButtons,      // Settings: what the program does, on every organ
    CombinationButtons,  // Settings: the generals, divisionals and sequencer
    OrganControls,       // Organ: its stops, couplers, pistons and controls
    OrganPedals,         // Organ: its expression shoes and its own crescendo
  };
  struct Row {
    juce::String section, name;
    MidiTargetKind kind = MidiTargetKind::Switch;
    Id id = 0;
    bool latching = false;
    bool moved = false;  // a pedal or a level, learned by moving it
  };
  MidiListPanel(MasterpieceProcessor& p, Of of);
  ~MidiListPanel() override;

  void resized() override;
  void paint(juce::Graphics& g) override;

  // For tests: the rows the filter shows, and what their buttons do.
  const std::vector<Row>& rows() const { return shown_; }
  juce::String mapping(const Row& r) const;
  void setFilter(const juce::String& text);
  void learn(int row, bool inTurn);
  void skip();
  void stopLearning();
  void clear(int row);
  void clearAll();
  void choosePedal(int row, int pedal) const;
  // One kind of combination button, a step fewer or more.
  void step(Pistons kind, int direction);
  int learningRow() const { return armed_; }
  void poll();
  // The console's manuals listed before an organ is loaded, as many as its
  // default channels have (Settings > MIDI > Keyboards).
  static constexpr int kManualsWithNoOrgan = 5;

private:
  void timerCallback() override;
  int getNumRows() override { return static_cast<int>(shown_.size()); }
  void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
  void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override { learn(row, false); }
  void selectedRowsChanged(int) override { showState(); }
  juce::String signature() const;
  void fill();
  void refilter();
  void showState();

  MasterpieceProcessor& proc_;
  const Of of_;
  std::vector<Row> all_, shown_;
  juce::String filled_;
  int armed_ = -1;
  bool inTurn_ = false;
  juce::String before_;  // the armed row's mapping when it was armed

  juce::TextEditor filter_;
  juce::ToggleButton mappedOnly_{TRANS("Mapped only")};
  // The numbers of combination buttons kept from organ to organ.
  juce::ToggleButton sameCounts_{TRANS("Same combination buttons on every organ")};
  // How many of each there are, as the Combinations window shows them (#1910).
  struct Count {
    Pistons kind;
    juce::String name;
    juce::Label label;
    juce::TextButton fewer{"-"}, more{"+"};
  };
  std::vector<std::unique_ptr<Count>> counts_;
  void showCounts();
  // The step of the master volume's buttons and the levels they stop at.
  static int itemOf(float db) { return 1000 + juce::roundToInt(db * 10.0f); }
  juce::Label volumeLabel_;
  juce::ComboBox volumeStep_, volumeLow_, volumeHigh_;
  juce::ListBox list_;
  juce::Label state_;
  juce::TextButton learn_{TRANS("Learn")}, turn_{TRANS("Learn in turn")}, skip_{TRANS("Skip")},
      clear_{TRANS("Clear")}, window_{TRANS("MIDI window...")}, clearAll_{TRANS("Clear all")},
      pedal_{TRANS("Console pedal")};
  void askPedal();
};

}  // namespace mp::ui
