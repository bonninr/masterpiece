// The changes being made to an organ: every edit with its undo, and the organ
// as they make it look. It knows nothing of windows, and nothing of the
// engine but what `Live` answers.
#pragma once

#include "../mp_core/OrganEdits.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mp::editor {

// A thing drawn on the console.
struct Thing {
  enum class Kind { Picture, Text, Keyboard };
  Kind kind = Kind::Picture;
  Id id = 0;
  auto operator<=>(const Thing&) const = default;
};

struct Way {
  Thing thing;
  int x = 0, y = 0;
};

struct Box {
  int x = 0, y = 0, width = 0, height = 0;
  bool holds(int px, int py) const { return px >= x && px < x + width && py >= y && py < y + height; }
};

// What the loaded organ knows of itself, and its outline does not.
struct Live {
  // Where a thing is on the page on show; nothing for one that is not on it.
  std::function<std::optional<Box>(Thing)> box;
  // The switch of the drawstop a player pulls for this stop.
  std::function<Id(Id stop)> knobOf;
  // The one switch that stands for a control and its copies on other pages.
  std::function<Id(Id sw)> original;
  // The ranks a stop reaches through the wires to the pallets.
  std::function<std::vector<StopRankEntry>(Id stop)> ranksOf;
  // The divisions that are played from keys, the pedal first.
  struct Keys {
    Id division = 0;
    int lowest = 36, count = 61;
    bool pedal = false;
  };
  std::function<std::vector<Keys>()> divisions;
};

// A stop to be added.
struct NewStop {
  std::string name;
  Id division = 0;
  struct Part {
    Id rank = 0;  // of this organ, as it is; 0: the one that follows
    OrganEdits::Rank made;
    OrganEdits::Source source;  // the organ `made` is from; no name: this one
    std::optional<int> firstKey, keys, shift;
  };
  std::vector<Part> ranks;
};

class EditSession {
public:
  // `base`: the organ without the changes, as outlineOf() gives it.
  // `folder`: where its own pictures are.
  EditSession(std::shared_ptr<const OrganModel> base, OrganEdits edits, std::string folder, Live live = {});

  const OrganEdits& edits() const { return now_; }
  const OrganModel& base() const { return *base_; }
  // The organ with the changes, but for its pipes; another one after each.
  std::shared_ptr<const OrganModel> look() const { return look_; }
  // What could not be made of them.
  const std::vector<std::string>& notes() const { return notes_; }
  // Counts the changes and the steps back.
  int version() const { return version_; }

  // ---- undo ----
  // Changes with the same `merge` in a row are one step, until settle().
  bool change(const std::string& what, const std::function<void(OrganEdits&)>& f, const std::string& merge = {});
  void settle() { merge_.clear(); }
  // All that `f` changes is one step; with `merge`, the same one as what bore
  // that name just before.
  void together(const std::function<void()>& f, const std::string& merge = {});
  // Runs at the end of every change, in the same step, with the organ already
  // as the change makes it look. Says whether it changed something more.
  std::function<bool(OrganEdits&)> follow;
  bool canUndo() const { return !undo_.empty(); }
  bool canRedo() const { return !redo_.empty(); }
  std::string undoes() const { return undo_.empty() ? std::string() : undo_.back().what; }
  std::string redoes() const { return redo_.empty() ? std::string() : redo_.back().what; }
  bool undo();
  bool redo();

  // ---- the file ----
  bool changed() const { return !same(now_, saved_); }
  void saved() { saved_ = now_; }
  // The organ is loaded with the changes as they are.
  void opened() {
    opened_ = now_;
    parts_.clear();
  }
  // They change what the engine plays: the organ has to be loaded again.
  bool soundsOther() const;
  // For what is no edit, the organ's name and number in its file: in every
  // step alike.
  void always(const std::function<void(OrganEdits&)>& f);
  const std::string& folder() const { return folder_; }
  void moveTo(const std::string& folder);

  // ---- what is there ----
  const ImageSetInstance* picture(Id instance, Id* page = nullptr) const;
  const TextInstance* text(Id id, Id* page = nullptr) const;
  // What a picture works; 0 for nothing of that kind.
  Id switchOf(Id instance) const;
  Id controlOf(Id instance) const;
  Id stopOf(Id instance) const;
  // The frames of a knob, on and off, from 1; 0 when the organ says none.
  std::pair<int, int> framesOf(Id instance) const;
  // The knobs of a stop, the main one first.
  std::vector<Id> knobsOf(Id stop) const;
  // It has pipes. A coupler or a noise may be a stop in the organ as well.
  bool plays(Id stop) const;
  // The texts that go with a picture: those placed from it, one that stands
  // on a knob, and one close by with the name of what the knob works.
  std::vector<Id> textsOf(Id instance) const;
  // How a stop's ranks are written, for a copy of it or to change them; what
  // is played through pallets gets ranks of its own, made in `into`.
  std::vector<OrganEdits::StopRank> ranksOf(Id stop, OrganEdits& into) const;
  // The name of the stop, the switch or the shoe a picture works.
  std::string nameOf(Id instance) const;

  // A picture of the organ's own.
  struct Picture {
    Id image = 0;
    int on = 0, off = 0;  // its frames, for a switch
    int used = 0;
    Id like = 0;  // one that has it
  };
  // Those that things like this one have, the most used first; for 0, the
  // ones that work nothing.
  std::vector<Picture> pictures(Id instance) const;

  // A rank under a stop.
  struct Part {
    std::string name;
    EditRef rank;
    OrganEdits::Source source;  // the organ it is from, when it is not this one
    OrganEdits::Rank made;
    int firstKey = 36, keys = 61, shift = 0;
  };
  const std::vector<Part>& parts(Id stop) const;  // until the next change
  // The engine plays the ranks it has now, though maybe at another level.
  bool isLoaded(Id stop) const;
  // The keys of a division, and the divisions that have any.
  Live::Keys keysOf(Id division) const;
  std::vector<Live::Keys> keyed() const { return live_.divisions ? live_.divisions() : std::vector<Live::Keys>(); }

  // ---- edits ----
  // `layout`: the console's layout on show; a thing without a place of its
  // own on it is moved on the first.
  bool move(const std::vector<Way>& ways, int layout, const std::string& merge = {});
  bool place(Thing thing, std::optional<int> x, std::optional<int> y, std::optional<int> width, std::optional<int> height, int layout,
             const std::string& merge = {});
  // Beside the others, at so far from them; the new ones come back. A knob
  // of a stop brings a stop of its own on the same ranks, unless `sameStop`.
  std::vector<Thing> clone(const std::vector<Thing>& things, int dx, int dy, bool sameStop = false);
  // Off the console. A stop goes with its last knob.
  bool remove(const std::vector<Thing>& things);
  bool layer(const std::vector<Thing>& things, bool front);
  bool toPage(const std::vector<Thing>& things, Id page);

  // Each with the texts that bear its name.
  bool renameStop(Id stop, const std::string& name, const std::string& merge = {});
  bool renameSwitch(Id sw, const std::string& name, const std::string& merge = {});
  bool renameControl(Id control, const std::string& name, const std::string& merge = {});
  bool renameDivision(Id division, const std::string& name, const std::string& merge = {});
  bool renameOrgan(const std::string& name, const std::string& merge = {});
  bool label(Id text, const std::string& what, const std::function<void(OrganEdits::Label&)>& f, const std::string& merge = {});
  bool element(Id instance, const std::string& what, const std::function<void(OrganEdits::Element&)>& f, const std::string& merge = {});
  bool stop(Id stop, const std::string& what, const std::function<void(OrganEdits::Stop&)>& f, const std::string& merge = {});
  bool toDivision(Id stop, Id division);

  // How a thing is to look.
  struct Dress {
    EditRef image;
    int on = 0, off = 0;
    Box whole, touch;       // its picture, and the part of it that is touched
    Id like = 0;            // its name is written as on this one
    bool lettered = false;  // the picture has the name in it
    std::optional<bool> tiled;
  };
  // Each in the middle of where it is.
  bool dress(const std::vector<Id>& instances, const std::function<std::optional<Dress>(OrganEdits&, Id)>& as, int layout, const std::string& merge = {});

  // The ranks under a stop, by their places in parts().
  bool keys(Id stop, size_t part, const std::string& what, const std::function<void(OrganEdits::StopRank&)>& f, const std::string& merge = {});
  // For this stop alone: a rank that others play too is copied first.
  bool sound(Id stop, size_t part, const std::string& what, const std::function<void(OrganEdits::Rank&)>& f, const std::string& merge = {}) {
    return sound({{stop, part}}, what, f, merge);
  }
  // Several ranks, of whatever stops, in one step.
  using Ranks = std::vector<std::pair<Id, size_t>>;
  bool sound(const Ranks& ranks, const std::string& what, const std::function<void(OrganEdits::Rank&)>& f, const std::string& merge = {});
  bool addPart(Id stop, const NewStop::Part& part);
  // These in place of those it has.
  bool setParts(Id stop, const std::vector<NewStop::Part>& parts);
  bool dropPart(Id stop, size_t part);

  // Pages.
  // `backdrops`: the pictures of another page it is to have too.
  Id addPage(const std::string& name, int width, int height, const std::vector<Id>& backdrops = {});
  bool renamePage(Id page, const std::string& name, const std::string& merge = {});
  bool movePage(Id page, int by);
  bool removePage(Id page);
  std::vector<Id> pages() const;  // as they are shown

  // Something new on a page.
  Thing addText(Id page, const std::string& text, int x, int y, Id beside = 0);
  Thing addPicture(Id page, EditRef image, int x, int y, int width, int height, bool tiled);
  // Where a new thing goes: over the page's photographs, for a knob over all.
  int layerOn(Id page, bool knob) const;
  // The picture in the file, once however many things have it.
  static EditRef imageIn(OrganEdits& e, const OrganEdits::Image& image);
  // What only things that are gone had goes with them.
  static void sweep(OrganEdits& e);
  // The stop with a knob; `like` is a knob of the organ whose picture and
  // text it takes.
  Id addStop(const NewStop& stop, Id page, EditRef image, int x, int y, int frameOn, int frameOff, Id like = 0);
  // The number of an organ that stops are taken from.
  static int source(OrganEdits& e, const std::string& name, Id organId, const std::string& file);

private:
  struct Step {
    OrganEdits edits;
    std::string what;
  };
  struct Works {
    Id switchId = 0, controlId = 0;
    int on = 0, off = 0;
  };
  static bool same(OrganEdits a, const OrganEdits& b) {
    a.next = b.next;
    return a == b;
  }
  void refresh();
  bool step(std::vector<Step>& from, std::vector<Step>& to);
  OrganEdits::Element& elementIn(OrganEdits& e, Id instance) const;
  OrganEdits::Label& labelIn(OrganEdits& e, Id text) const;
  OrganEdits::Stop& stopIn(OrganEdits& e, Id stop) const;
  int copyText(OrganEdits& e, const TextInstance& t, EditRef page, EditRef element, int dx, int dy) const;
  void moveIn(OrganEdits& e, const Way& way, int layout) const;
  void dropStop(OrganEdits& e, Id stop) const;
  OrganEdits::Element copyOf(const ImageSetInstance& in, EditRef page, int dx, int dy) const;
  OrganEdits::Stop& ranksIn(OrganEdits& e, Id stop) const;
  static OrganEdits::StopRank made(OrganEdits& e, const NewStop::Part& part);
  OrganEdits::Rank copyOfRank(Id rank) const;
  OrganEdits::Rank* rankIn(OrganEdits& e, Id stop, size_t part) const;
  bool writesName(const TextInstance& t, const std::string& name) const;
  // A title of a page: the division's name, or the organ's.
  void renameTexts(OrganEdits& e, const std::string& was, const std::string& name) const;

  std::shared_ptr<const OrganModel> base_, look_;
  OrganEdits now_, saved_, opened_;
  std::string folder_;
  Live live_;
  std::vector<std::string> notes_;
  std::vector<Step> undo_, redo_;
  std::string merge_, together_;
  int version_ = 0;
  std::unordered_map<Id, std::pair<Id, size_t>> pictureAt_, textAt_;  // the page, and the place on it
  std::unordered_map<Id, Works> works_;
  std::unordered_map<Id, Id> stopOfSwitch_, knobSwitch_;  // by the knob's switch; by the stop
  std::unordered_map<Id, std::vector<Id>> copies_;        // the drawn switches of one control
  Id original(Id sw) const { return live_.original ? live_.original(sw) : sw; }
  mutable std::unordered_map<Id, std::vector<Part>> parts_;
};

// "Principal\n8'" and "principal 8'" are one name.
std::string plainName(const std::string& text);

}  // namespace mp::editor
