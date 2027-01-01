// An organ file of the program's own: GrandOrgue's .organ text, with sections
// of its own for what that format has no words for.
//
// One format, two uses. A changed organ names the organ it is made from
// (MasterpieceBase) and holds the changes alone: the files of that organ are
// read and never written, and the changed one is an organ beside it. A new
// organ has the plain GrandOrgue sections of its manuals and its console in
// the same file. Both take stops of other installed organs, and stops the
// program sounds itself, side by side: under one stop a rank of each kind may
// stand next to another.
//
// Everything the program adds to the file starts with "Masterpiece", and a
// section is one thing changed or added. What it does not know stays in the
// file as it was written: comments, a plain organ's own keys, the keys of a
// later version.
//
// The changes are made in the organ's model as it is read, before anything is
// built from it: from there on a stop that was added is a stop like any other.
#pragma once

#include "OrganModel.h"
#include "OwnScale.h"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mp {

// The file's lines as they stand. A change rewrites the one line it is on.
class OrganText {
public:
  OrganText() = default;
  explicit OrganText(const std::string& utf8);
  std::string text() const;

  bool has(const std::string& section) const;
  // As written, each once, in the file's order.
  std::vector<std::string> sections() const;
  std::vector<std::pair<std::string, std::string>> keys(const std::string& section) const;
  std::optional<std::string> get(const std::string& section, const std::string& key) const;
  void add(const std::string& section);  // at the end, unless it is there
  void set(const std::string& section, const std::string& key, const std::string& value);
  void remove(const std::string& section, const std::string& key);
  void removeSection(const std::string& section);

private:
  struct Line {
    std::string raw, key, value;  // no key: a comment, an empty line
  };
  struct Section {
    std::string name, id;     // the id is the name in lower case
    std::vector<Line> lines;  // the header first, but for what stands above them all
  };
  std::vector<Section> parts_;
  Line* find(const std::string& section, const std::string& key);
};

// A thing of the organ: one the base organ has, by its number there, or one
// the file adds, by the number of its section. "12" and "+3" in the file.
struct EditRef {
  int n = 0;
  bool added = false;

  static EditRef of(Id id) { return {id, false}; }
  static EditRef own(int number) { return {number, true}; }
  explicit operator bool() const { return n != 0; }
  bool operator==(const EditRef&) const = default;
  bool operator<(const EditRef& o) const { return added != o.added ? added < o.added : n < o.n; }
};

struct OrganEdits {
  static constexpr int kFormat = 1;
  // The highest number of a section, and the most ranks under one stop.
  static constexpr int kHighest = 250000;
  static constexpr int kMostRanks = 64;

  // Where a thing is drawn, in each of the console's four layouts. What a set
  // leaves unsaid stays as the base organ has it.
  struct Spot {
    std::optional<int> x, y, width, height;
    // Another picture on this layout than on the first; for an element only.
    EditRef image;
    bool operator==(const Spot&) const = default;
  };
  using Spots = std::array<Spot, 4>;

  // `base`: the thing of the base organ it changes; 0 for one that is added.
  struct Page {  // [MasterpiecePageNNN]
    Id base = 0;
    std::optional<std::string> name;
    std::optional<int> order, width, height;
    std::optional<bool> hidden;
    bool operator==(const Page&) const = default;
  };

  // A picture that lies beside the organ file, one frame or several.
  struct Image {  // [MasterpieceImageNNN]
    std::vector<std::string> files;
    std::string mask;
    // How the program's library made it, for the editor to make it again with
    // another text: "LibraryStyle", "LibraryText", ….
    std::map<std::string, std::string> library;
    // The part of it a click counts on; all of it when not said.
    Spot touch;
    bool operator==(const Image&) const = default;
  };

  // A picture on a page, and what it works.
  struct Element {  // [MasterpieceElementNNN]
    Id base = 0;
    EditRef page, image;
    Spots at;
    std::optional<int> layer;
    std::optional<bool> tiled;  // the picture repeats over its width and height
    std::optional<bool> hidden;
    // What it works: a stop, or a switch or a sliding control of the base
    // organ, which may have a knob already.
    EditRef stop;
    Id switchId = 0, controlId = 0;
    // The frames for on and off, counted from 1.
    std::optional<int> frameOn, frameOff;
    bool operator==(const Element&) const = default;
  };

  struct Label {  // [MasterpieceLabelNNN]
    Id base = 0;
    EditRef page;
    std::optional<std::string> text;
    Spots at;  // the box the text stands in
    std::optional<std::string> font;
    std::optional<int> size;
    std::optional<bool> bold, italic;
    std::optional<int> colour;  // 0xRRGGBB
    // In its box, or beside its place without one: 1 left or top, 2 right or
    // bottom, 3 the middle.
    std::optional<int> across, down;
    EditRef element;  // it is placed from this one, and moves with it
    std::optional<bool> hidden;
    bool operator==(const Label&) const = default;
  };

  struct Keyboard {  // [MasterpieceKeyboardNNN]
    Id base = 0;
    EditRef page;
    Spots at;
    std::optional<bool> hidden;
    bool operator==(const Keyboard&) const = default;
  };

  // The names of a coupler, a piston, a shoe.
  struct Named {  // [MasterpieceSwitchNNN], [MasterpieceControlNNN]
    Id base = 0;
    std::optional<std::string> name;
    bool operator==(const Named&) const = default;
  };

  struct Division {  // [MasterpieceDivisionNNN]
    Id base = 0;
    std::optional<std::string> name;
    // The box and the tremulant of the stops added to it, where it has none
    // of its own to take them from.
    std::optional<int> enclosure, tremulant;
    bool operator==(const Division&) const = default;
  };

  struct Source {  // [MasterpieceSourceNNN]
    std::string name, file;
    Id organId = 0;
    bool operator==(const Source&) const = default;
  };

  // A rank that is added: a copy of one of this organ with a level and a
  // tuning of its own, one of another organ, or one the program sounds.
  struct Rank {  // [MasterpieceRankNNN]
    std::string name;
    int source = 0;  // the organ it is from; 0: this one
    Id rank = 0;     // its number there, and its name, which finds it in another edition
    std::string rankName;
    std::optional<double> gain, tuning;  // dB, cents
    // How much faster than recorded its releases die away, in dB a second: for
    // a rank from a larger church than the organ's.
    std::optional<double> releaseDecay;
    // The layers of its pipes that are left out: a take with the tremulant on.
    std::vector<int> layersLeftOut;
    // What the program makes it from ("StopType", "Footage", …), for the part
    // of the program that sounds it. Empty for a rank of samples.
    std::map<std::string, std::string> recipe;
    bool operator==(const Rank&) const = default;
  };

  struct StopRank {
    EditRef rank;
    // The keys that play it and how far up it they start; the whole keyboard
    // and the pipe of the key's own note when they are not said.
    std::optional<int> firstKey, keys, shift;
    bool operator==(const StopRank&) const = default;
  };

  struct Stop {  // [MasterpieceStopNNN]
    Id base = 0;
    std::string was;  // its name in the base organ, which finds it in another edition
    std::optional<std::string> name;
    Id division = 0;
    std::optional<bool> hidden;  // taken out of the organ
    std::optional<bool> drawn;   // when the organ opens
    std::vector<StopRank> ranks;  // in place of the base's; empty: as they are
    bool operator==(const Stop&) const = default;
  };

  // ------------------------------------------------------------------------

  std::string name;  // the organ's
  Id organId = 0;    // its own for good: settings, pistons and MIDI are kept under it
  // The organ it is made from; no file: the plain sections of this one.
  std::string baseFile, baseName;
  Id baseId = 0;
  // The church the program's own pipes are heard in.
  std::optional<double> reverbSeconds, reverbWidth;

  std::map<int, Page> pages;
  std::map<int, Image> images;
  std::map<int, Element> elements;
  std::map<int, Label> labels;
  std::map<int, Keyboard> keyboards;
  std::map<int, Named> switches, controls;
  std::map<int, Division> divisions;
  std::map<int, Source> sources;
  std::map<int, Rank> ranks;
  std::map<int, Stop> stops;

  // The next number. None is given twice: a piston saved with a stop that is
  // gone does not draw a new one.
  int next = 1;
  int take() { return next++; }

  bool operator==(const OrganEdits&) const = default;

  // Whether a file is one of the program's own; the quick question first.
  static bool inText(const std::string& text) { return text.find("Masterpiece") != std::string::npos; }
  static bool isOne(const OrganText& text);
  // What the file says, and in `notes` what it says that makes no sense.
  static OrganEdits read(const OrganText& text, std::vector<std::string>& notes);
  // Written over what the file said before.
  void write(OrganText& text) const;

  // The change of a thing of the base organ, or a new one with nothing in it.
  template <typename T>
  static T& changeOf(std::map<int, T>& all, Id base, int& next) {
    for (auto& [n, t] : all)
      if (t.base == base) return t;
    T t;
    t.base = base;
    return all[next++] = std::move(t);
  }
};

// The numbers what is added has in the model, the same at every load. An
// organ's own stay below them, and the program's couplers above.
enum class EditKind { Page = 1, Image, Element, Label, Style, Stop, StopSwitch, Rank };
Id editId(EditKind kind, int number);
// A pipe of an added rank: 128 to a rank, by its place in it.
Id editPipeId(int rank, int place);
bool isEditId(Id id);
// The section an added thing is in; 0 for any other id.
int editNumber(EditKind kind, Id id);

inline Id idOf(EditKind kind, EditRef r) { return r.added ? editId(kind, r.n) : r.n; }
inline EditRef refOf(EditKind kind, Id id) { return isEditId(id) ? EditRef::own(editNumber(kind, id)) : EditRef::of(id); }

// The folder of the organ file, as a package of the model.
inline constexpr Id kOwnFolderPackage = -1;

// An organ stops are taken from, read whole; no model when it cannot be.
struct OpenedOrgan {
  std::shared_ptr<const OrganModel> model;
  std::string root;  // the folder its files start from
  // Packages of it that are elsewhere.
  std::unordered_map<Id, std::string> folders;
  // Its controls as it opens, 0 to 127. One that is not here is wide open.
  std::unordered_map<Id, int> atRest;
  // How it is tuned, where its definition takes each recording for in tune.
  std::optional<ScaleCents> recorded;
};
// `whyNot` gets the reason, for a person to read.
using OrganOpener = std::function<OpenedOrgan(const OrganEdits::Source&, std::string& whyNot)>;

// What an organ file was opened from, kept with the model for the editor.
struct EditedOrgan {
  std::string file;      // the organ file itself
  std::string baseFile;  // the definition it is made from; empty: its own sections
  OrganEdits edits;
  // Its ranks as the engine loaded them: the file may say other levels since.
  std::map<int, OrganEdits::Rank> loadedRanks;
  // The organ without the changes, without its pipes (outlineOf).
  OrganModel base;
  // What the changes make of the samples to load (applyEdits).
  std::string samples;
};

// All of an organ but its pipes, its samples and its wind: what the editor
// and the console show of it.
OrganModel outlineOf(const OrganModel& model);

// Makes the changes in a model just read. What cannot be made is left out,
// and `notes` says so. Returns a stamp of what they change in the samples to
// load, other organs' and those no stop has any more; empty for the base
// organ's own, which its cache then serves. `scale`: how the organ is tuned,
// where its definition takes each recording for in tune.
std::string applyEdits(const OrganEdits& edits, const std::string& folder, const OrganOpener& open, OrganModel& model,
                       std::vector<std::string>& notes, const std::optional<ScaleCents>& scale = std::nullopt);

// Of a recipe: the value of a key, whatever its capitals, and "Principal 8'"
// for all of it.
const std::string* recipeValue(const std::map<std::string, std::string>& recipe, const std::string& key);
std::string recipeName(const std::map<std::string, std::string>& recipe);
// Gives the pipes of a rank without recordings the pitches its recipe says.
void tuneGenerated(Rank& rank);

// The same for an outline: the names, the pages and what is drawn on them, for
// the editor to show a change at once.
void applyLook(const OrganEdits& edits, OrganModel& outline, std::vector<std::string>& notes);

}  // namespace mp
