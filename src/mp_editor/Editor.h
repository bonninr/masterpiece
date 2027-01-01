// The organ editor in the main window: edit mode on the console of the open
// organ, with its layer, its pane, and the way to the file and back.
#pragma once

#include "Builder.h"
#include "Catalogue.h"
#include "EditLayer.h"
#include "EditPane.h"
#include "EditSession.h"
#include "Library.h"
#include "Offers.h"

#include "../mp_audio/OrganExtension.h"
#include "../mp_audio/VoicingSelection.h"
#include "../mp_ui/EditTool.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <map>
#include <memory>
#include <set>

namespace mp::editor {

class Editor final : public mp::ui::EditTool, public EditLayer::Host, private juce::Timer {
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
  // Written into the organs folder and opened in edit mode.
  void makeNew(const NewOrgan& what);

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
  // The stops to choose from, and the ready panels.
  const std::vector<Shelf>& shelves() const { return shelves_; }
  const std::vector<ReadyPanel>& readyPanels() const { return panels_; }
  void gather();
  Catalogue& catalogue() { return catalogue_; }
  // Where a new stop would go: the division of what is marked, or of most on
  // the page.
  Id divisionHere() const;
  // Each with a knob on this page.
  void addStops(const std::vector<Pick>& picks, Id division);
  // Their ranks, to the stop that is marked.
  void addRanks(const std::vector<Pick>& picks);
  // Each to one of the marked knobs, in the place of the stop it has.
  void chooseStops(const std::vector<Pick>& picks);
  // The marked knobs of stops, as they are read; and those stops, each once.
  std::vector<Id> markedStops() const;
  std::vector<Id> stopsInHand() const;
  // The rank of the open organ that sounds this one; 0 for none.
  Id loadedRank(const EditSession::Part& part) const;
  // A page with the stops of a ready panel; an empty one for -1.
  void addPanel(int ready, Id division);
  // How long the church in the releases of a loaded rank takes to fall 60 dB;
  // 0 where none is heard.
  double churchOf(Id rank);
  // The pipes of other organs in the marked stops: at the level of the stops
  // beside them, and no longer in the church than they are.
  bool canMatch() const;
  void match();
  // The marked stops alone, whatever is drawn, on one key or on those the
  // player presses. It goes with the marks from stop to stop, and ends where
  // nothing sounds.
  bool canListen() const { return !heard().ranks.empty(); }
  bool isListening() const { return listening_; }
  void listen(bool on);
  // The key asked for, or the nearest one that sounds them.
  int listenKey() const;
  void setListenKey(int key);
  // The key the player went to meanwhile.
  void followKey();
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
  void fillShelves();
  // A knob of this page with its name beside it, for a new one to look like.
  std::optional<Id> knobLike() const;
  // Free places for so many knobs beside what is marked, or beside the others
  // of the division. `cell`: a knob at 0, 0 with the name that goes with it.
  std::vector<juce::Point<int>> spots(int count, juce::Rectangle<int> cell, Id division) const;
  // As its organ has it, or at the level of the organ's own stops there.
  NewStop stopFor(const Pick& pick, Id division);
  // How large a new knob is to be, and one from the library for a new stop.
  int knobSize() const;
  const RecipeGround& groundOf(Id division);
  void takeRoom(EditSession& s, Id division);
  // A loaded rank of another organ, and where it plays.
  struct Guest {
    int rank = 0, source = 0;  // their sections in the file
    Id stop = 0, division = 0;
  };
  std::vector<Guest> guests() const;
  void match(const std::vector<Guest>& guests);
  // Heard on the organ that is loaded. The church takes a moment to make: it
  // follows once its slider rests.
  void hear();
  void hearRoom(const OrganEdits& edits);
  VoicingTarget heard() const;
  void timerCallback() override;
  // `reload`: open the saved organ when it has to be loaded again.
  void saveTo(const juce::File& to, bool reload, std::function<void(bool)> then);
  void askName(std::function<void(juce::String)> then);
  void askNew();
  void readReady();
  void tell(const juce::String& title, const juce::String& text);

  mp::ui::MasterpieceEditor& window_;
  MasterpieceProcessor& proc_;
  EditLayer layer_;
  EditPane pane_;
  Library library_;
  Catalogue catalogue_;
  Shelf own_;
  std::vector<Shelf> shelves_, ready_;
  std::vector<ReadyPanel> panels_;
  std::map<Id, RecipeGround> grounds_;
  std::map<Id, double> churches_;
  std::set<int> fresh_;  // ranks of other organs that the next load brings
  std::pair<std::optional<double>, std::optional<double>> room_;  // as it is heard
  std::set<std::string> made_, named_;  // its files that are there; all that some step named
  std::string madeIn_;
  Id shownPage_ = 0;
  std::unique_ptr<EditSession> session_;
  std::set<Id> couplers_, tremulants_, pistons_;  // their switches
  juce::File draft_;                              // new pictures, until the first save
  bool reopening_ = false, asking_ = false;
  bool listening_ = false;
  int listenKey_ = 60, playedKey_ = -1;
  VoicingTarget before_;  // what the test note was for
  juce::TimedCallback keyWatch_{[this] { followKey(); }};
  std::function<void(bool)> afterLoad_;
  std::vector<Thing> markAfter_;
  juce::File next_;  // to be edited once it is open
  juce::WeakReference<Editor>::Master masterReference;
  friend class juce::WeakReference<Editor>;
};

}  // namespace mp::editor
