// The organ editor in the main window: edit mode on the console of the open
// organ, with its layer, its pane, and the way to the file and back.
#pragma once

#include "EditLayer.h"
#include "EditPane.h"
#include "EditSession.h"
#include "Library.h"

#include "../mp_ui/EditTool.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <map>
#include <memory>
#include <set>

namespace mp::editor {

class Editor final : public mp::ui::EditTool, public EditLayer::Host {
public:
  Editor(mp::ui::MasterpieceEditor& window, MasterpieceProcessor& proc);
  ~Editor() override;

  // ---- what the window asks (EditTool) ----
  bool isOn() const override { return session_ != nullptr; }
  void toggle() override;
  void newOrgan() override;
  juce::Component& pane() override { return pane_; }
  juce::Component& layer() override { return layer_; }
  void leave(std::function<void()> then) override;
  bool isReopening() const override { return reopening_; }
  void loadEnded(bool ok) override;
  bool keyPressed(const juce::KeyPress& key) override;

  // ---- what the layer asks ----
  EditSession* session() override { return session_.get(); }
  void edit(const std::function<void(EditSession&)>& f) override;
  void marksChanged() override;
  void menu(juce::Point<int> onScreen, juce::Point<int> onPage) override;
  void open(Thing thing) override;
  bool key(const juce::KeyPress& k) override { return keyPressed(k); }
  juce::String nameOf(Thing thing) const override;

  // ---- what the pane asks ----
  enum class Kind { Stop, Coupler, Tremulant, Piston, Shoe, Switch, Picture, Text, Manual };
  Kind kindOf(Thing thing) const;
  static juce::String kindName(Kind kind);
  const std::vector<Thing>& marked() const { return layer_.marked(); }
  EditLayer& marks() { return layer_; }
  mp::ui::ConsoleView& console();
  MasterpieceProcessor& processor() { return proc_; }
  // The page on show, and its layout.
  Id page() const;
  int layout() const;
  void undo();
  void redo();
  // Into the organ's file; the first time it asks for a name. `then` says
  // whether it was saved.
  void save(std::function<void(bool)> then = {});
  void saveAs(const juce::String& name, std::function<void(bool)> then = {});
  bool isBusy() const { return reopening_; }
  // Opens an organ in the window; the tests open it at once.
  std::function<void(const juce::File&)> reopen;
  EditPane& paneForTest() { return pane_; }

  // The knobs work while it is on, and nothing is marked.
  void setPlaying(bool playing);
  bool isPlaying() const { return layer_.isPlaying(); }

  // What a thing may look like: the organ's own pictures, and the library's.
  Library& library() { return library_; }
  // Those of these things that are of the first one's kind.
  std::vector<Id> alike(const std::vector<Thing>& things) const;
  EditSession::Picture pictureOf(Id instance) const;
  std::optional<Art> artOf(Id instance) const;
  static Library::For purposeOf(Kind kind);
  // Of the library's, in this style, as it would be on this thing.
  Art artFor(const Library::Style& style, Id instance) const;
  void dress(const std::vector<Id>& things, const EditSession::Picture& picture);
  void dress(const std::vector<Id>& things, const std::function<Art(Id)>& art, const std::string& merge = {});

  // The things that can be added.
  void addText();
  void addPage();
  void addPicture();
  void addMenu(juce::PopupMenu& m) const;
  bool added(int item);
  void duplicate(bool sameStop = false);
  void remove();
  // In line, or at even distances, by the outer edges of what is marked.
  enum class Line { Left, Centre, Right, Top, Middle, Bottom, Across, Down };
  void align(Line line);

private:
  void start();
  void stop();
  void show();
  // The library's pictures say the name of what they work, at their size.
  bool follow(OrganEdits& e);
  void makePictures();
  juce::Result write(const juce::File& to);
  // `reload`: open the saved organ when it has to be loaded again.
  void saveTo(const juce::File& to, bool reload, std::function<void(bool)> then);
  void askName(std::function<void(juce::String)> then);
  void tell(const juce::String& title, const juce::String& text);

  mp::ui::MasterpieceEditor& window_;
  MasterpieceProcessor& proc_;
  EditLayer layer_;
  EditPane pane_;
  Library library_;
  std::set<std::string> made_, named_;  // its files that are there; all that some step named
  std::string madeIn_;
  Id shownPage_ = 0;
  std::unique_ptr<EditSession> session_;
  std::set<Id> couplers_, tremulants_, pistons_;  // their switches
  juce::File draft_;                              // new pictures, until the first save
  bool reopening_ = false, asking_ = false;
  std::function<void(bool)> afterLoad_;
  std::vector<Thing> markAfter_;
  juce::WeakReference<Editor>::Master masterReference;
  friend class juce::WeakReference<Editor>;
};

}  // namespace mp::editor
