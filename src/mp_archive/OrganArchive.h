// Organs played straight from the RAR packages they are distributed in.
//
// A sample set arrives as one or more archives -- a single .rar, numbered
// packages ("01_Name...rar", "02_Name...rar"), parts ("Name_part01...rar"),
// or a multi-volume set ("Name.part1.rar", "Name.part2.rar") -- holding the
// same tree an installed organ has: OrganDefinitions/ and
// OrganInstallationPackages/<id>/. Unpacking one takes as much disk again as
// the set itself, often tens of gigabytes.
//
// This reads them in place. The small files (the organ definition, the
// console artwork, the package definitions) are unpacked into a folder of
// their own, so the loader and the console find an ordinary organ there. The
// samples -- almost all of the bytes -- never touch the disk: the sample
// library asks for them here and gets them, decompressed, in memory.
//
// RAR can only be read front to back: a solid archive has to be decompressed
// from the start to reach any file, and even a non-solid one is found by
// walking its headers. So samples are delivered in ARCHIVE order, one pass per
// archive, never looked up one by one.
#pragma once

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mp {

// A package the system will not let us open by its name: on Android, a file
// chosen in the system's picker is reached through a descriptor the system
// opens for us, and its path cannot be opened again. A platform that has such
// files installs this hook; it returns a fresh descriptor (with its own
// position) for a path it knows, or -1, and the archive reader opens every
// package through it. No hook, as on the desktop: every path is opened as is.
using ArchiveOpenHook = int (*)(const std::string& path);
void setArchiveOpenHook(ArchiveOpenHook hook);

// True for a name the importer treats as an organ package: a .rar, or a
// GrandOrgue .orgue (any case).
bool isOrganArchive(const std::string& path);

// An organ definition of Hauptwerk's format, by its name. Version 3 of the
// format named its files with dots where later ones use underscores:
// "Wildervank.Organ.Hauptwerk.xml". The contents are the same.
bool isHauptwerkDefinition(const std::string& path);

// The organ's name as its definition file gives it: the file's own, without
// the format's ending in either spelling.
std::string definitionTitle(const std::string& path);

// A sample, by its name: a format Masterpiece reads, or the locked one (.hbw)
// of the program the set was made for.
bool isSampleFile(const std::string& path);

// What an archive is, from its first headers alone: enough to say why it
// cannot be read before trying, and to write down what was found.
struct ArchiveKind {
  enum class Format { Unknown, Rar4, Rar5, Zip };
  Format format = Format::Unknown;
  bool solid = false;
  bool multiVolume = false;      // one volume of a set
  bool firstVolume = false;      // ...and the first one (RAR 4 says so)
  bool encryptedHeaders = false; // even the file names are locked
  bool encryptedFiles = false;   // the first file is password-protected
  bool unreadable = false;       // there, and the system refused to open it
  // Not an archive, and why, for a message that says what to do (#1166):
  bool textFile = false;         // text (a web page, an error) saved under its name
  bool organDefinition = false;  // a Hauptwerk XML or GrandOrgue INI definition
  bool zeroFilled = false;       // only zeros: a download that never wrote
  int64_t bytes = 0;
  // "RAR 4, solid, 6.70 GB"
  std::string describe() const;
};
ArchiveKind inspectArchive(const std::string& path);

class OrganArchive {
public:
  // Called by the archive worker, with a fraction in 0..1, or -1 if the
  // amount of work is unknown. Return false to stop at a file boundary.
  using Progress = std::function<bool(double)>;
  struct Entry {
    size_t archive = 0;   // which of archives()
    std::string path;     // as stored, '/'-separated
    int64_t size = 0;
    bool encrypted = false;
  };

  // Find the archives that belong with `path` -- itself, its volumes, and
  // its sibling packages in the same folder -- and read their headers.
  bool open(const std::string& path, std::string& error);

  // The two halves of open(). discover() only lists the folder, which is
  // enough for identity(); index() reads every header, which for a solid
  // archive means decompressing all of it.
  bool discover(const std::string& path, std::string& error);
  // With `unpackDir`, the definitions and artwork are unpacked as their
  // headers come by, and unpackSmallFiles() has only what failed here left to
  // do: a split set's headers lie across all of it, so a second walk to its
  // last image cost as long as the listing (#321, Ashton: 458 s after 451 s).
  bool index(std::string& error, const Progress& progress = {}, const std::string& unpackDir = {});
  // Between the two: each archive's first header, which is where most
  // reasons it cannot be read are -- a solid RAR 4, a password, a volume
  // without its set. Cheap: a few kilobytes of each.
  bool inspect(std::string& error);

  // What discover() and index() found, a line each, for the log: the
  // archives, their kind and size, how many files. A player's report is only
  // as good as this.
  const std::vector<std::string>& report() const { return report_; }

  // The index, kept beside the unpacked files so a solid archive is walked
  // once, not on every load. loadIndex() refuses an index whose archives
  // have changed size or gone.
  bool saveIndex(const std::string& file) const;
  bool loadIndex(const std::string& file);
  // The same index for the volumes discover() found now, which may be a copy
  // of the set somewhere else: each volume is matched by file name and size,
  // not by where it was, and takes its new place. The set is the same one --
  // the folder is named by the archives' identity -- so its index still holds.
  bool loadIndexFor(const std::string& file);

  // Each archive is the list of its volume files, in order.
  const std::vector<std::vector<std::string>>& archives() const { return archives_; }
  const std::vector<Entry>& entries() const { return entries_; }

  // The organ definitions inside, as stored paths.
  std::vector<std::string> definitions() const;

  // The entry at a path relative to the organ's root, matched without regard
  // to case or separator, as the loader's own file lookups are. Null if none.
  const Entry* find(const std::string& relativePath) const;

  // Unpack everything that is not audio into `dir`, keeping the archive's
  // own layout. A Hauptwerk definition stored at the top level is placed in
  // OrganDefinitions/, where the loader looks for its root.
  //
  // A file that does not read -- a CRC error, a download cut short -- is a
  // line in `damaged` and the rest are still unpacked: one bad console image
  // is not a reason to refuse the organ. Whether the organ can open is then
  // the caller's question: it can if its definition came out. False only for
  // a file that cannot be written.
  bool unpackSmallFiles(const std::string& dir, std::string& error,
                        std::vector<std::string>& damaged, const Progress& progress = {}) const;
  // The file name of an archive's first volume, for messages.
  std::string archiveName(size_t index) const;

  // Read the entries at `wanted` (lower-case, '/'-separated paths) of one
  // archive, in its own order, calling `deliver` with each file's bytes.
  // `deliver` returns false to stop. `stopped`, when given, is asked before
  // each file the walk passes, wanted or not: in a solid archive the next
  // wanted file can be gigabytes on, and a cancelled load ends there (#1139).
  // Safe to run for several archives at once, one thread each.
  using Deliver = std::function<bool(const std::string& path, std::vector<char>&& bytes)>;
  using Stopped = std::function<bool()>;
  bool read(size_t archive, const std::unordered_set<std::string>& wanted,
            const Deliver& deliver, std::string& error, const Stopped& stopped = {}) const;

  // `wanted`, a set for each archive, cut in shares for as many as `threads`
  // threads to read() side by side, the largest first. The files of a RAR that
  // is not solid are compressed on their own: each thread can have a part. A
  // solid archive is one share: each file in it needs the ones before.
  struct Share {
    size_t archive = 0;
    std::unordered_set<std::string> wanted;
    int64_t bytes = 0;
  };
  std::vector<Share> shares(const std::vector<std::unordered_set<std::string>>& wanted, size_t threads) const;

  // The key find() and read() use for a path.
  static std::string key(const std::string& path);

  // Where a stored file belongs in an organ's tree, '/'-separated: its own
  // path, except a Hauptwerk definition stored at the top, which goes in
  // OrganDefinitions/ beside the packages.
  static std::string placedPath(const std::string& stored);

  // A stable name for this set of archives: their names and sizes. Used for
  // the folder its small files are unpacked into.
  std::string identity() const;

  // Composite definitions (#289) play packages that come with other organs:
  // the Jehmlich composite plays the Kecskemet and the Szombathely sets'
  // samples. join() adds another set's archives, opened on their own, to
  // these; a file already here keeps its place.
  void join(const OrganArchive& other);
  // The archives in these folders that carry one of `packages` (six-digit
  // folder names, "001745"), read from their first headers: the first volume
  // of each set, a second download passed over.
  static std::vector<std::string> carryingIn(const std::vector<std::string>& folders,
                                             const std::set<std::string>& packages);

private:
  bool readIndex(const std::string& file, bool checkVolumes);
  std::vector<std::string> report_;
  // The archive that was opened; the others were found beside it.
  std::string chosen_;
  std::vector<std::vector<std::string>> archives_;
  std::vector<Entry> entries_;
  std::unordered_map<std::string, size_t> byKey_;
  // Keys index() unpacked into its unpackDir.
  std::unordered_set<std::string> unpacked_;

  // index() for a split RAR 4 set that is not solid: its volumes listed side
  // by side, and the small files unpacked from the volume each begins in.
  // False, with entries_ untouched, when the set is not one or a volume does
  // not follow; error is "cancelled" only when progress said stop.
  bool indexVolumesAtOnce(size_t archive, const Progress& scanned, const std::string& unpackDir,
                          std::string& error);
};

// The folder an organ was unpacked into records the archives it came from,
// so that reopening it -- as the last organ, from favourites -- finds its
// samples again. These write and read that record.
bool writeArchiveMarker(const std::string& dir, const std::string& archivePath);
std::string readArchiveMarker(const std::string& organRoot);

}  // namespace mp
