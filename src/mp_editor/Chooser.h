// The list beside the console to choose a stop, a rank or a panel from.
#pragma once

#include "Offers.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace mp::editor {

class Editor;

class Chooser final : public juce::Component, private juce::ListBoxModel {
public:
  // A new stop; a rank more, or another stop, for what is marked; a page.
  enum class What { Stop, Rank, Other, Panel };
  // What was asked for the last time: it is there again the next.
  struct Memory {
    Wanted stops, panels;
    std::string shelf;  // by its name: their order changes
    Id division = 0;
  };
  Chooser(Editor& editor, What what, Memory& memory, std::function<void()> back);
  ~Chooser() override;
  What what() const { return what_; }
  // There is more to choose from.
  void refresh();
  void add();

  void paint(juce::Graphics& g) override;
  void resized() override;
  bool keyPressed(const juce::KeyPress& key) override;

  // ---- for the tests ----
  int rows() const { return static_cast<int>(rows_.size()); }
  juce::String rowText(int row) const;
  void search(const juce::String& words);
  void pick(const std::vector<int>& rows);

private:
  struct Row {
    juce::String name, detail;
    Pick pick;
  };
  int getNumRows() override { return static_cast<int>(rows_.size()); }
  void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
  juce::String getNameForRow(int row) override;
  void selectedRowsChanged(int row) override;
  void listBoxItemDoubleClicked(int, const juce::MouseEvent&) override { add(); }
  void returnKeyPressed(int) override { add(); }
  juce::MouseCursor getMouseCursorForRow(int) override { return juce::MouseCursor::PointingHandCursor; }
  bool asksDivision() const { return what_ == What::Stop || what_ == What::Panel; }
  void fillShelves();
  void fillRows();
  Wanted& wanted() { return what_ == What::Panel ? memory_.panels : memory_.stops; }

  Editor& editor_;
  const What what_;
  Memory& memory_;
  juce::Label title_, note_, divisionName_;
  juce::TextButton back_, add_;
  juce::TextEditor search_;
  juce::ComboBox shelf_, family_, feet_, division_;
  juce::ListBox list_;
  std::vector<Row> rows_;
  std::vector<Id> divisions_;
  bool filling_ = false;
};

}  // namespace mp::editor
