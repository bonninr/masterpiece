// The organ editor as the main window sees it. The desktop program registers
// one (src/mp_editor); a build without it has no menu entries for it.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>

namespace mp {
class MasterpieceProcessor;
}

namespace mp::ui {

class MasterpieceEditor;

class EditTool {
public:
  virtual ~EditTool() = default;
  virtual bool isOn() const = 0;
  // Into edit mode and out of it.
  virtual void toggle() = 0;
  // A new organ, open in edit mode.
  virtual void newOrgan() = 0;
  // While on: the pane beside the console, and the layer over it, in the
  // console's own parent.
  virtual juce::Component& pane() = 0;
  virtual juce::Component& layer() = 0;
  // Out of edit mode, then `then`. Asks first when there are changes that
  // are not saved, and does nothing more when the player stays.
  virtual void leave(std::function<void()> then) = 0;
  // The organ being opened is the one just saved here: edit mode stays.
  virtual bool isReopening() const = 0;
  // After every load, whether it ended well or not.
  virtual void loadEnded(bool ok) = 0;
  // A key that no text field took.
  virtual bool keyPressed(const juce::KeyPress& key) = 0;
};

using EditMaker = std::unique_ptr<EditTool> (*)(MasterpieceEditor&, MasterpieceProcessor&);

inline EditMaker& editMaker() {
  static EditMaker maker = nullptr;
  return maker;
}

}  // namespace mp::ui
