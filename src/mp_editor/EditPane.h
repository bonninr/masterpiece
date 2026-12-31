// The pane beside the console in edit mode: undo and save, what can be added,
// and the fields of what is marked.
#pragma once

#include "EditSession.h"
#include "Form.h"

#include "../mp_ui/ScrollHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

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
  void pageForm(EditSession& s);
  void thingForm(EditSession& s, Thing thing);
  void severalForm(EditSession& s);
  void placeRows(Thing thing);
  void commonRows();
  void button(juce::TextButton& b, const juce::String& text, const juce::String& tip, std::function<void()> press);

  Editor& editor_;
  juce::Label name_;
  juce::TextButton undo_, redo_, save_, done_;
  juce::Label add_;
  std::vector<std::unique_ptr<juce::TextButton>> adders_;
  Form form_;
  mp::ui::ScrollHost scroll_{form_, 100, [this] { return form_.heightFor(form_.getWidth()); }};
  bool focusName_ = false;
};

}  // namespace mp::editor
