// The pane beside the console in edit mode: undo and save, what can be added,
// and the fields of what is marked.
#pragma once

#include "Chooser.h"
#include "EditSession.h"
#include "Form.h"

#include "../mp_ui/ScrollHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

namespace mp::editor {

class Editor;

class EditPane final : public juce::Component, private juce::AsyncUpdater {
public:
  explicit EditPane(Editor& editor);
  ~EditPane() override;
  // Something else is marked, or another page is on show.
  void rebuild();
  // The same things, with other values.
  void refresh();
  void focusName();
  // The pictures the marked things can have.
  void choosePicture(bool choose = true);
  // Neither the pictures nor the sound: something else is marked.
  void showFields();
  // The list of what can be added, in place of the fields; chose() ends it.
  void choose(Chooser::What what);
  void chose();
  Chooser* chooser() { return chooser_.get(); }
  // The sound of the ranks that have no recordings.
  void showSound(bool show = true);
  // The fields, up to date.
  Form& form() {
    handleUpdateNowIfNeeded();
    return form_;
  }

  void paint(juce::Graphics& g) override;
  void resized() override;
  bool keyPressed(const juce::KeyPress& key) override;

private:
  void handleAsyncUpdate() override;
  // What the form is made for; another one needs other fields.
  juce::String shape() const;
  void pageForm(EditSession& s);
  void thingForm(EditSession& s, Thing thing);
  void severalForm(EditSession& s);
  void pictureForm(EditSession& s, const std::vector<Id>& things);
  void pictureRow(const std::vector<Id>& things);
  void rankRows(Id stop);
  // The test note of the marked stops, and its key.
  void listenRow();
  Form::Button matchButton();
  Form::Button soundButton(std::function<void()> press);
  void soundForm(EditSession& s, const std::vector<Id>& stops);
  void placeRows(Thing thing);
  void commonRows();
  void button(juce::TextButton& b, const juce::String& text, const juce::String& tip, std::function<void()> press);

  Editor& editor_;
  juce::Label name_;
  juce::TextButton undo_, redo_, save_, done_, add_, play_;
  Form form_;
  mp::ui::ScrollHost scroll_{form_, 100, [this] { return form_.heightFor(form_.getWidth()); }};
  std::unique_ptr<Chooser> chooser_;
  std::vector<std::unique_ptr<Chooser>> gone_;  // done with, until the next message
  Chooser::Memory memory_;
  bool focusName_ = false, choosing_ = false, sounding_ = false, turned_ = false;
  int soundOf_ = -1;  // the rank of the only stop; -1: all there are
  juce::String shape_;
  std::vector<Thing> shown_;
};

}  // namespace mp::editor
