// Masterpiece ODF loader — HW full (*.Organ_Hauptwerk_xml) + CODM.
// Bootstrap: OdfEdit v2.22 object list (40 types) + HW2GO link lessons.
// Strategy per docs/format-spec/00-strategy.md:
//  - streaming XML parse (100MB+ files), preserve unknown tables (warn, not fail)
//  - ID-link phase (OdfEdit do_links_between_objects equivalent)
//  - CODM compile with HW defaults (MP-CODM-HWv9)
//  - WAV-only v1; detect HBW/HBX + licence-gated, report rank list.
#pragma once
#include "OrganEdits.h"
#include "OrganModel.h"
#include <functional>
#include <string>
#include <vector>

namespace pugi {
class xml_document;
}

namespace mp {

struct OdfDiagnostics {
  std::vector<std::string> errors;
  std::vector<std::string> warnings;
  std::vector<std::string> skipped; // OdfEdit SKIPPED lesson: never silent-drop
  std::vector<Id> danglingIds;
  std::vector<std::string> missingSampleFiles;
  std::vector<std::string> encryptedSamples;
  // Validation queries (format-spec/01-required-tables.md):
  std::vector<Id> switchesWithoutCombinationElements;
  std::vector<std::string> jambOverflows; // >38/division
  std::vector<int> unmappedAsgnCodes;
  std::vector<Id> stopsWithoutRanks; // M1.3: stop has no StopRank rows
  std::vector<int> unmappedActionTypes; // M1.3: KeyAction codes beyond the M1 matrix
  std::vector<Id> defaultEngagedSwitches; // M1.3: informational (capture baseline)
  // M3: SwitchLinkage action codes we do not model. Reported rather than
  // treated as a plain follow, because guessing here silently rewires an organ
  // (ADR-002).
  std::vector<int> unmappedLinkageCodes;
  std::vector<Id> switchLinkageDangling; // linkage naming a switch that is not there
  // Switches the definition marks momentary that draw a stop, and which are
  // read as latching (#445).
  std::vector<Id> latchedDrawstops;
  std::vector<std::string> missingImageFiles; // M1.4: element/mask bitmaps absent on disk
  std::vector<Id> emptyDisplayPages; // M1.4: page with no instances and no texts
  std::vector<Id> unreferencedImageSets; // M1.4: set never instanced on any page
  std::vector<std::string> codmUnmappedElements; // M1.5: CODM ObjectTypes without a compiler
  std::vector<std::string> codmUnhandledFields; // M1.5: CODM table.field names the compiler ignores
  // Full definitions, with Options::reportUnreadFields: "Table.Field (n row(s):
  // up to three of its values)" for each field that holds a value in some row
  // and that nothing read.
  std::vector<std::string> unreadFields;
  std::vector<Id> layersUncoveredVelocity; // M2.1: layer ids with velocity gaps
  std::vector<Id> deadReleaseBranches; // M2.1: release ids linked to missing attacks
  std::vector<Id> enclosuresWithoutShades;   // M2.3: enclosure-without-shades
  std::vector<Id> tremulantsDepthZero;       // M2.3: trem-depth-zero-but-enabled
  std::vector<Id> unmappedContinuousControls; // M2.4: continuous-control-unmapped
  std::vector<Id> noiseRanksWithoutSample;   // M2.4: noise-rank-without-sample
  std::vector<Id> controlLinkageCycles;      // M2.4: shoe/crescendo feedback loop
  std::vector<std::string> unknownTemperaments; // M2.2: temperament-unknown-code
  // M2.2: pipe-pitch-out-of-range. A bare id cannot be triaged, so each entry
  // carries what produced the pitch.
  struct PipePitchFault {
    Id pipeId = 0;
    Id rankId = 0;
    std::string rankName;
    int midiNote = 0;
    int harmonicNum = 0;
    double hz = 0.0;
  };
  std::vector<PipePitchFault> pipesPitchOutOfRange;
  bool ok() const { return errors.empty(); }
};

class OdfLoader {
public:
  using ProgressFn = std::function<void(float, const std::string&)>;

  struct Options {
    bool includeKeyNoises = true;
    std::string organRootDir;         // for Sample file existence checks
    // Stop after _General. Enough to find out which organ this is — its name
    // and its UniqueOrganID — without parsing a 60 000-row Sample table to do
    // it. Used to locate an organ's saved settings before deciding to load it.
    bool headerOnly = false;
    // Fill OdfDiagnostics::unreadFields. Off for an ordinary load: it walks
    // the whole definition a second time.
    bool reportUnreadFields = false;
    // A GrandOrgue set's own tremulant moves the level only, and its swell
    // box the level only. A player can ask for more, per organ (#833):
    // a pitch swing in step with each pipe's level swing, and the format's
    // default shade filter on every box.
    bool grandOrgueTremulantPitch = false;
    bool grandOrgueSwellFilter = false;
    // The program can sound a rank that has a recipe and no recordings. An
    // organ of nothing else is an error where it cannot.
    bool recipes = false;
    // For the organs of the program's own files (OrganEdits). The changes as
    // the editor holds them, in place of those in the file, with the folder
    // their pictures are in: with them any organ can be opened changed.
    const OrganEdits* edits = nullptr;
    std::string editsFolder;
    // Where an organ is now that is not where the file says: its definition,
    // or nothing.
    std::function<std::string(const std::string& name, Id organId)> findOrgan;
    // Where the packages of an organ are that stops are taken from, when they
    // may be elsewhere than beside its definition. Empty: they are there.
    std::function<std::string(const OrganModel&, const std::string& root)> rootOf;
    // Opens an organ that stops are taken from; the loader's own when null.
    OrganOpener openOrgan;
    // What the controls of an organ are at once it has started, for the
    // levels of the stops taken from it.
    std::function<std::unordered_map<Id, int>(const OrganModel&)> controlsAtRest;
    // The notes in the files of some of an organ's samples, MIDI numbers with
    // their fraction, for an organ whose definition tells no pitch.
    std::function<std::unordered_map<Id, double>(const OrganModel&, const std::vector<Id>& samples, const std::string& root)> notesInFiles;
    // How many organs deep: one may take stops from another that does.
    int depth = 0;
  };

  // Detect by header/extension: full vs CODM vs SQLite-exported XML.
  static OdfType detectType(const std::string& xmlHead, const std::string& fileName);

  // Load from file. Runs parse -> link -> compile(CODM) -> audio/control graph hooks.
  // Never throws on unknown tables; records warnings. Errors only for fatal XML/ID faults.
  bool load(const std::string& odfPath, const Options& opts,
            OrganModel& outModel, OdfDiagnostics& outDiag,
            ProgressFn progress = {});

  // Load from memory (tests + SQLite round-trip).
  bool loadFromXmlString(std::string xml, const std::string& fileNameHint,
                         const Options& opts, OrganModel& outModel,
                         OdfDiagnostics& outDiag);

private:
  // The same from the parsed document. `head` is the start of its text, for a
  // root element that does not say which format it is.
  bool loadFromDocument(const pugi::xml_document& doc, const std::string& head, const std::string& fileNameHint,
                        const Options& opts, OrganModel& outModel, OdfDiagnostics& outDiag);
  // A definition as it stands; `organ` holds the bytes of an .organ file.
  bool loadPlain(const std::string& odfPath, const std::string& organ, const Options& opts,
                 OrganModel& outModel, OdfDiagnostics& outDiag);
  // One with the program's own changes made in it.
  bool loadChanged(const std::string& odfPath, const std::string& organ, bool ownFile,
                   const OrganEdits& edits, const Options& opts, OrganModel& outModel,
                   OdfDiagnostics& outDiag);
};

// A native file chooser may resolve a symlinked OrganDefinitions directory
// before returning the selected file. If the physical file belongs underneath
// the OrganDefinitions directory of one of the known library roots, rebuild
// the equivalent path through that logical directory.
std::string restoreLogicalOdfPath(
    const std::string& odfPath,
    const std::vector<std::string>& libraryRoots);

// Given the path to a *.Organ_Hauptwerk_xml (or *.CustomOrgan_Hauptwerk_xml)
// file, return the directory OrganInstallationPackages and OrganDefinitions
// hang off. Ordinarily that is just the ODF's grandparent — <root>/
// OrganDefinitions/Foo.Organ_Hauptwerk_xml -> <root> — but a set someone has
// reorganised with symbolic links (moving OrganDefinitions, or
// OrganInstallationPackages, or a single package folder inside it, onto
// another drive) can hand back an odfPath whose plain parent-directory walk
// no longer lines up with where the audio actually lives, because a symlink
// resolved to a differently-named ancestor somewhere along the way. Tried as
// given first, then with the path's symlinks resolved, keeping whichever one
// actually has an OrganInstallationPackages sibling; falls back to the
// as-given answer if neither does, so a loose ODF with no installation
// packages at all is unaffected.
std::string deriveOrganRoot(const std::string& odfPath);

// Of these library roots, the first whose OrganInstallationPackages holds the
// packages this model names, or an empty string. For a definition whose path
// cannot lead to its audio: both standard folders linked to unrelated drives
// leave no shared parent to find. Checking the package ids the definition
// names is what makes the answer right rather than a guess -- a library that
// holds other organs is passed over.
std::string findLibraryHolding(const std::vector<std::string>& roots,
                               const OrganModel& model);

} // namespace mp
