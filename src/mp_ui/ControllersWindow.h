// SPDX-License-Identifier: GPL-3.0-only
// Controllers (#1652): a matrix controller drawn as it sits on the desk, from
// its device file: its case, pads, printed buttons, faders and knobs. Select
// a pad and pick what it works in the picker; the side panel sets the colour
// it lights in when on and when off. The device files that come with the
// program cover the Launchpad line and the APC mini; an XML file from
// another player adds a device (D#1653).
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../mp_audio/MasterpieceProcessor.h"
#include "../mp_control/DeviceProfile.h"

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace mp::ui {

// A row of colour squares: a pad's colour when on, or when off.
class ColourSwatches : public juce::Component {
public:
  struct Swatch {
    juce::Colour colour;
    int value = 0;
    juce::String name;
  };
  std::vector<Swatch> items;
  int chosen = -1;  // the value shown as chosen, -1 none
  std::function<void(int)> onPick;
  void paint(juce::Graphics& g) override;
  void mouseUp(const juce::MouseEvent& e) override;

private:
  int indexAt(juce::Point<int> p) const;
};

// The organ's stops, couplers, tremulants and pistons, the program's
// combination buttons (#1763), or the organ's continuous controls, with a
// filter, type tabs and division chips. Enter or a double click picks; a stop
// clicked on the console while it is open picks it too.
class ControlPicker : public juce::Component, private juce::ListBoxModel, private juce::Timer {
public:
  struct Item {
    MidiTargetKind kind = MidiTargetKind::Switch;
    Id id = 0;
    juce::String name, division;
    int group = 0;
    juce::Colour dot;
  };
  // onPick returns the header for the next pad, or an empty string to close.
  ControlPicker(MasterpieceProcessor& p, bool controls, juce::String header,
                std::function<juce::String(MidiTargetKind, Id)> onPick);
  ~ControlPicker() override;
  void resized() override;
  void paint(juce::Graphics& g) override;
  // The items shown now, for tests.
  const std::vector<size_t>& shown() const { return shown_; }
  const std::vector<Item>& items() const { return items_; }
  void setFilter(const juce::String& text);
  bool keyPressed(const juce::KeyPress& key) override;
  std::function<void()> onClose;

private:
  int getNumRows() override;
  void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
  void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override;
  void returnKeyPressed(int row) override;
  void timerCallback() override;
  void refilter();
  void pick(size_t item);
  void snapshot();

  MasterpieceProcessor& proc_;
  bool controls_;
  std::function<juce::String(MidiTargetKind, Id)> onPick_;
  std::vector<Item> items_;
  std::vector<size_t> shown_;
  std::vector<juce::String> divisions_;
  int group_ = 0;
  int division_ = 0;  // 0 all, else divisions_[division_ - 1]
  juce::Label header_;
  juce::TextEditor filter_;
  juce::OwnedArray<juce::TextButton> tabs_, chips_;
  juce::ListBox list_;
  std::vector<std::pair<Id, bool>> engaged_;
};

class ControllersPanel : public juce::Component, private juce::Timer {
public:
  explicit ControllersPanel(MasterpieceProcessor& p);
  ~ControllersPanel() override;
  void paint(juce::Graphics& g) override;
  void resized() override;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseDoubleClick(const juce::MouseEvent& e) override;

  static std::vector<DeviceProfile> loadProfiles();
  static juce::File profilesFolder();
  static std::optional<DeviceProfile> readProfile(const juce::File& f, std::string* why = nullptr);
  static juce::Colour padColour(const DeviceProfile& profile, int lamp);

  // For pictures and tests: the device by its index in the profiles, the
  // pads or the fader selected, and the picker the window opens for them.
  void chooseProfile(int index) {
    picked_ = true;
    choose(index);
  }
  void selectPads(std::vector<size_t> pads);
  void selectFader(int index);
  std::unique_ptr<ControlPicker> makePicker();
  // What the picker does with its choice: the selected pads work it.
  void assignSelected(PadTarget target);
  // Puts every pad and fader of the devices changed here back as it was when
  // this window opened (#1763); what other windows learned since stays.
  void undo();
  bool canUndo() const { return undo_.isEnabled(); }
  // Undo counts from now: the window has opened, or an organ has loaded.
  void markOpened();
  // Waits for no pad any more.
  void endFinding();

private:
  void timerCallback() override;
  void choose(int index);
  void fillOutputs();
  void fillDevices();
  void chooseUnit(size_t index);
  void chooseOutput(const juce::String& label);
  // The lists again once a device is plugged in or taken out.
  void followPorts();
  // The pad or fader a message comes from, selected; false when it is none.
  bool showFound(const MidiSource& s);
  void openProfile();
  void openPicker();
  void rightClickMenu();
  void showSelection();
  void layoutDevice();
  void assignPad(size_t padIndex, PadTarget target);
  // A pad or fader changed here: Undo can take it back.
  void edited();
  void colourSelection(bool on, int value);
  void advance();
  const DeviceProfile* profile() const;
  juce::Rectangle<float> padBounds(int row, int col) const;
  // Where a pad is drawn: its cell, a black key half a key to the right.
  juce::Rectangle<float> padBounds(const DevicePad& pad) const;
  // A device that works stops only from itself (a small keyboard) binds its
  // pads to the console found on the chosen output; false when none is.
  bool bindDevice();
  juce::Rectangle<float> faderBounds(size_t index) const;
  bool overPads(const DeviceFader& f) const;
  std::string output() const;
  std::string faderOutput() const;
  int lampForName(const juce::String& name) const;
  int lampForColour(const char* name) const;
  int lampForTarget(PadTarget target) const;

  MasterpieceProcessor& proc_;
  std::vector<DeviceProfile> profiles_;
  int chosen_ = 0;
  juce::Label deviceName_, outputName_, hint_;
  juce::ComboBox device_, output_;
  juce::TextButton setUp_, faders_, open_, undo_;
  // For Undo: the map as the window found it, the organ loads counted then,
  // and the devices changed here with the outputs their lights went to.
  struct Changed {
    DeviceProfile device;
    std::vector<std::string> outputs;
  };
  MidiMap opened_;
  int loads_ = 0;
  std::vector<Changed> changed_;
  // What the lists were filled from, and whether the player has chosen in them.
  juce::StringArray outputs_;
  size_t inputs_ = 0;
  bool picked_ = false;
  std::vector<DeviceUnit> units_;
  std::string faderOutput_;

  // The drawing: the device's case, its cell size, each grid row's top and
  // height (a row of faders is taller than a row of pads).
  juce::Rectangle<float> case_;
  float cell_ = 60.0f, x0_ = 0.0f;
  std::vector<float> rowY_, rowH_;

  // The selection and the side panel.
  std::vector<size_t> selected_;
  int fader_ = -1;
  juce::Rectangle<int> selectionBox_, autoBox_;
  juce::Label selTitle_, selNames_, selDetail_, onLabel_, offLabel_;
  ColourSwatches onSwatches_, offSwatches_;
  juce::TextButton assign_, clear_, copy_, paste_, find_;
  int copiedOn_ = -1, copiedOff_ = -1;
  juce::Label autoTitle_, padsLabel_, coloursLabel_;
  juce::TextButton perRow_, inOrder_, byFamily_, byDivision_, oneColour_, assignAll_;
  bool finding_ = false;
  int listen_ = 0;
  // A small keyboard not found among the open inputs: its keys take no stops,
  // as they would also answer to the manuals.
  bool unbound_ = false;
  std::unique_ptr<juce::DocumentWindow> pickerWindow_;
};

class ControllersWindow : public juce::DocumentWindow {
public:
  explicit ControllersWindow(MasterpieceProcessor& p);
  void closeButtonPressed() override;

protected:
  // Closing only hides it: Undo counts from each time it opens, and a pad
  // waited for is waited for no more.
  void visibilityChanged() override;

private:
  ControllersPanel* panel_ = nullptr;
};

}  // namespace mp::ui
