// GrandOrgue organ definitions, read by converting them.
//
// A GrandOrgue sample set describes its organ in an INI-style .organ file:
// manuals, stops, ranks of pipes, couplers, tremulants, enclosures, and the
// panels they are drawn on. Masterpiece does not load that format itself.
// This translates it into the Hauptwerk definition the loader already reads
// -- as an XML document in memory, never written to disk -- and the organ is
// then loaded exactly like any other. Nothing downstream knows it came from
// a .organ file.
//
// The translation takes GrandOrgue's own semantics wherever the two formats
// differ, and says so where Hauptwerk has no equivalent:
//
//   * a manual is both a keyboard and a division, so it becomes one of each,
//     joined by a key action;
//   * a pipe's release is, by default, the tail of its own attack file,
//     found at the file's cue point: it becomes a release sample on the same
//     file that starts at that marker;
//   * a stop that carries its pipes itself, as older sets do, gets a rank
//     made from them;
//   * a synthesised tremulant modulates amplitude only, as GrandOrgue's does;
//   * an enclosure lowers the level of the pipes on its windchest groups,
//     with no filter, as GrandOrgue's does.
//
// A rank may name a stop type (StopType=) in place of its pipes' files: the
// program sounds it itself, where it can.
//
// GrandOrgue has no organ id, so one is made from a hash of the file: the
// same file is always the same organ, with its own settings.
#pragma once

#include <string>
#include <vector>

namespace pugi {
class xml_document;
}

namespace mp {

// The switches the import gives GrandOrgue's own setter buttons, for the code
// that treats them as the player's own (#248).
inline constexpr int kGrandOrgueSetterSwitch = 12900;          // its Set button
inline constexpr int kGrandOrgueGeneralCancelSwitch = 12950;   // its GC button


// True for a GrandOrgue definition (*.organ), by name.
bool isGrandOrgueDefinition(const std::string& path);

struct GrandOrgueImportReport {
  std::string xml;                 // the Hauptwerk definition, when ok
  std::string error;               // why not, when not ok
  std::vector<std::string> notes;  // what was approximated or left out
  bool noSamples = false;          // every rank names a stop type, and none a file
  bool ok = false;
};

// What such a file says: unpacked when it is gzip-compressed, in UTF-8.
std::string grandOrgueText(const std::string& fileBytes);

// Convert the .organ file at `path`. Sample and image paths stay relative to
// the file's own folder, which the loader is given as the organ's root.
// `headerOnly` stops after the _General row: who the organ is, without the
// console layout, whose bitmaps are each looked for on disk. With `document`,
// the definition goes there and `xml` stays empty: the loader reads it as it
// was built, without printing a large set's 60 MB and parsing them again.
GrandOrgueImportReport convertGrandOrgue(const std::string& path, bool headerOnly = false,
                                         pugi::xml_document* document = nullptr);

// The same, from the file's text. `organRoot` is the folder its paths are
// relative to; the console layout needs it to measure the set's bitmaps, and
// without it only what the text states is drawn.
GrandOrgueImportReport convertGrandOrgueText(const std::string& text,
                                             const std::string& organRoot = "",
                                             bool headerOnly = false,
                                             pugi::xml_document* document = nullptr);

}  // namespace mp
