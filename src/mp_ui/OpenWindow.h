// Open: the player's favourite organs, then any other (#276).
//
// What the Open button shows once there is a favourite or an organ loaded: the list, in slot
// order or by use, to open with one touch; a search over it; each one dragged
// or moved up or down the list, renamed or removed; the organ now loaded added; and the file
// dialog for an organ that is not a favourite. Everything to do with getting
// an organ on the console is here, in the window the player opens to do it.
#pragma once

#include "../mp_audio/MasterpieceProcessor.h"
#include "Mobile.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace mp::ui {

class OpenPanel : public juce::Component, private juce::Timer {
public:
  // `open` loads an organ as Open does; `browse` asks for one in the file
  // dialog; `settings` opens an organ's settings before its samples are read
  // (#1802), and without it the rows have no Settings button. Each closes the
  // window.
  OpenPanel(MasterpieceProcessor& p, std::function<void(const juce::File&)> open,
            std::function<void()> browse, std::function<void(const juce::File&)> settings = {});
  // Out of line: the rows are a type of the .cpp file.
  ~OpenPanel() override;
  void resized() override;
  void paint(juce::Graphics& g) override;
  void visibilityChanged() override;
  // Show the window, or go straight to the file dialog when there is no
  // favourite to show and no organ loaded to add.
  static void show(MasterpieceProcessor& p, std::function<void(const juce::File&)> open,
                   std::function<void()> browse, std::function<void(const juce::File&)> settings = {});

private:
  class Row;
  void timerCallback() override;
  void refresh();
  void openSlot(int slot, bool settingsFirst = false);
  void move(int slot, int by);
  // A row dragged: it follows the mouse, and lands at the place it is let go.
  bool canDrag() const;
  void dragRow(Row& row, int y);
  void dropRow(int slot, int y);
  void rename(int slot);
  void close();
  // The organs installed in the organs folder (#1024), shown in place of the
  // favourites. Their rows count down from -1: row -1 is installed_[0].
  bool showsInstalled() const { return sort_.getSelectedId() == kInstalled; }
  static constexpr int kInstalled = 4;
  juce::Array<juce::File> installed_;

  MasterpieceProcessor& proc_;
  std::function<void(const juce::File&)> open_;
  std::function<void()> browse_;
  std::function<void(const juce::File&)> settings_;
  juce::TextEditor search_;
  juce::ComboBox sort_;
  juce::SharedResourcePointer<FingerScroll> scroll_;
  juce::Viewport viewport_;
  juce::Component rows_;
  std::vector<std::unique_ptr<Row>> rowViews_;
  juce::Label empty_;
  juce::Label status_;
  juce::TextButton addCurrent_{TRANS("Add the organ now loaded")};
  juce::TextButton another_{TRANS("Open an organ file...")};
  juce::TextButton install_{TRANS("Install organ package...")};
  juce::TextButton uninstall_{TRANS("Uninstall organ...")};
};

}  // namespace mp::ui
